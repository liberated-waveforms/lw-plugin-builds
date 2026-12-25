// Quefrency — cepstral formant shifter / morpher (Liberated Waveforms)
//
// One channel, one FFT size. STFT with a periodic Hann window on both analysis and
// synthesis, hop = N/4 (sum of w^2 = 1.5, so the overlap-add is scaled by 2/3).
//
// Per frame (A = carrier, B = formant source for the morph):
//   LA = log|FFT(a)|, cA = IFFT(LA)        real cepstrum of A
//   ceA = cA * lifter * (1 + res*bump)     envelope cepstrum, resonance peak just below the cutoff
//   cf  = cA * (1 - lifter)                harmonic cepstrum of A (fine structure)
//   ceB = same lifter on B's cepstrum      (only when morphing)
//   ce  = ceA + w*(ceB - ceA), n != 0      morph; w = morph * B-presence, c[0] (loudness) stays A's
//   cf -> cepstral gate
//   E = FFT(ce), F = FFT(cf), E'(k) = E(k / ratio)
//   |Y| = exp(E' + F), phase of A          re-convolve and resynthesise
// Morph 0, resonance 0, gate off, ratio 1  ->  E + F == LA, the output equals the input.
//
// B-presence: B's frame level mapped -70..-50 dBFS -> 0..1, so a silent or unrouted
// sidechain falls back to A's own envelope instead of flattening it.
//
// juce::dsp::FFT: forward is unscaled, inverse is scaled by 1/N (vDSP backend on macOS).
#pragma once
#include <juce_dsp/juce_dsp.h>
#include <vector>
#include <cmath>
#include <algorithm>

struct CepstralSnapshot {
    juce::SpinLock lock;
    std::vector<float> logMag, env, shifted, envB;
    int bins = 0;
    double sampleRate = 44100.0;
    float cutoffMs = 0.f, pitchHz = 0.f, bPresence = 0.f;
    bool fresh = false, hasB = false;
    void allocate(int maxBins) { logMag.assign((size_t) maxBins, 0.f); env = logMag; shifted = logMag; envB = logMag; }
};

class CepstralEngine {
public:
    struct Params {
        float ratio = 1.f;          // formant shift ratio
        float cutoffSamples = 64.f; // lifter cutoff in quefrency samples
        float resonance = 0.f;      // 0..1, peak on the envelope cepstrum just below the cutoff
        bool followPitch = false;   // keep cutoff below the detected pitch period
        float gateDb = -60.f;       // <= -60 means gate off
        float morph = 0.f;          // 0..1, envelope A -> envelope B
        double sampleRate = 44100.0;
    };

    void prepare(int fftOrder) {
        order = fftOrder; N = 1 << order; H = N / 4; bins = N / 2 + 1;
        fft = std::make_unique<juce::dsp::FFT>(order);
        win.resize((size_t) N);
        for (int i = 0; i < N; ++i)
            win[(size_t) i] = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * (float) i / (float) N);
        inRing.assign((size_t) N, 0.f); inRingB.assign((size_t) N, 0.f); outQ.assign((size_t) N, 0.f);
        spec.assign((size_t) (2 * N), 0.f); work.assign((size_t) (2 * N), 0.f);
        ceps.assign((size_t) N, 0.f); cepsB.assign((size_t) N, 0.f);
        ce.assign((size_t) N, 0.f); ceB.assign((size_t) N, 0.f); cf.assign((size_t) N, 0.f);
        logMag.assign((size_t) bins, 0.f); env.assign((size_t) bins, 0.f); envB.assign((size_t) bins, 0.f);
        fine.assign((size_t) bins, 0.f); shiftedEnv.assign((size_t) bins, 0.f);
        lifter.assign((size_t) (N / 2 + 1), 0.f); envLifter = lifter;
        reset();
    }

    void reset() {
        std::fill(inRing.begin(), inRing.end(), 0.f);
        std::fill(inRingB.begin(), inRingB.end(), 0.f);
        std::fill(outQ.begin(), outQ.end(), 0.f);
        inPos = outPos = hop = 0;
        smoothedCut = -1.f; period = 0; presence = 0.f;
    }

    int size() const { return N; }

    // a = carrier, b = formant source. Latency is exactly N samples.
    float process(float a, float b, const Params& p, CepstralSnapshot* snap) {
        inRing[(size_t) inPos] = a; inRingB[(size_t) inPos] = b; inPos = (inPos + 1) & (N - 1);
        const float y = outQ[(size_t) outPos]; outQ[(size_t) outPos] = 0.f; outPos = (outPos + 1) & (N - 1);
        if (++hop == H) { hop = 0; doFrame(p, snap); }
        return y;
    }

private:
    // windowed frame -> spec (complex) and log magnitude; returns frame level in dBFS
    float analyse(const std::vector<float>& ring, std::vector<float>& lm, float& maxL) {
        float energy = 0.f;
        for (int i = 0; i < N; ++i) {
            const float v = ring[(size_t) ((inPos + i) & (N - 1))] * win[(size_t) i];
            spec[(size_t) i] = v; energy += v * v;
        }
        std::fill(spec.begin() + N, spec.end(), 0.f);
        fft->performRealOnlyForwardTransform(spec.data(), true);
        maxL = -30.f;
        for (int k = 0; k < bins; ++k) {
            const float re = spec[(size_t) (2 * k)], im = spec[(size_t) (2 * k + 1)];
            const float l = std::log(std::sqrt(re * re + im * im) + 1.0e-9f);
            lm[(size_t) k] = l; maxL = std::max(maxL, l);
        }
        return 10.f * std::log10(energy / (0.375f * (float) N) + 1.0e-12f);
    }

    void cepstrum(const std::vector<float>& lm, std::vector<float>& c) {
        std::fill(work.begin(), work.end(), 0.f);
        for (int k = 0; k < bins; ++k) work[(size_t) (2 * k)] = lm[(size_t) k];
        fft->performRealOnlyInverseTransform(work.data());
        std::copy(work.begin(), work.begin() + N, c.begin());
    }

    void doFrame(const Params& p, CepstralSnapshot* snap) {
        const bool useB = p.morph > 0.f;

        // 1. B first (spec gets overwritten by A afterwards, A's phase is the one kept)
        if (useB) {
            float maxLB;
            const float db = analyse(inRingB, envB /* scratch for log|B| */, maxLB);
            cepstrum(envB, cepsB);
            const float target = juce::jlimit(0.f, 1.f, (db + 70.f) / 20.f);
            presence += 0.3f * (target - presence);
        } else presence = 0.f;

        // 2. A: analysis + real cepstrum
        float maxL;
        analyse(inRing, logMag, maxL);
        cepstrum(logMag, ceps);

        // 3. pitch from A's cepstral peak (60 Hz .. 1 kHz), voiced only
        const int qMin = std::max(2, (int) (p.sampleRate / 1000.0));
        const int qMax = std::min(N / 2 - 1, (int) (p.sampleRate / 60.0));
        period = 0;
        if (qMin < qMax) {
            int best = qMin;
            for (int n = qMin + 1; n <= qMax; ++n) if (ceps[(size_t) n] > ceps[(size_t) best]) best = n;
            if (ceps[(size_t) best] > kVoicing) period = best;
        }

        // 4. lifter cutoff + resonance
        float nc = p.cutoffSamples;
        if (p.followPitch && period > 0) nc = std::min(nc, 0.8f * (float) period);
        nc = juce::jlimit(2.f, (float) (N / 2 - 2), nc);
        smoothedCut = smoothedCut < 0.f ? nc : smoothedCut + 0.3f * (nc - smoothedCut);
        const float taper = std::max(1.f, 0.25f * smoothedCut), start = smoothedCut - taper;
        const float resGain = kMaxResonance * p.resonance;
        for (int n = 0; n <= N / 2; ++n) {
            const float fn = (float) n;
            const float w = fn <= start ? 1.f
                          : fn >= smoothedCut ? 0.f
                          : 0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi * (fn - start) / taper);
            const float d = (fn - start) / taper; // peak centred where the taper begins
            const float bump = std::abs(d) < 1.f ? 0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi * d) : 0.f;
            lifter[(size_t) n] = w;
            envLifter[(size_t) n] = n == 0 ? w : w * (1.f + resGain * bump);
        }

        // 5. split A into envelope / harmonic cepstra; resonance only touches the envelope
        for (int n = 0; n < N; ++n) {
            const int m = n <= N / 2 ? n : N - n;
            ce[(size_t) n] = ceps[(size_t) n] * envLifter[(size_t) m];
            cf[(size_t) n] = ceps[(size_t) n] * (1.f - lifter[(size_t) m]);
        }

        // 6. morph towards B's envelope (keep A's c[0] = overall level)
        const float wB = useB ? p.morph * presence : 0.f;
        if (useB) {
            for (int n = 0; n < N; ++n) {
                const int m = n <= N / 2 ? n : N - n;
                ceB[(size_t) n] = cepsB[(size_t) n] * envLifter[(size_t) m];
                if (n != 0) ce[(size_t) n] += wB * (ceB[(size_t) n] - ce[(size_t) n]);
            }
        }

        // 7. cepstral gate on the harmonic cepstrum, relative to its strongest component
        if (p.gateDb > -60.f) {
            float peak = 0.f;
            for (int n = 1; n <= N / 2; ++n) peak = std::max(peak, std::abs(cf[(size_t) n]));
            const float thr = peak * juce::Decibels::decibelsToGain(p.gateDb), knee = 0.5f * thr;
            if (thr > 0.f)
                for (int n = 0; n < N; ++n) {
                    const float a = std::abs(cf[(size_t) n]);
                    cf[(size_t) n] *= a >= thr ? 1.f : a <= knee ? 0.f : (a - knee) / knee;
                }
        }

        // 8. back to log spectra (A's spectrum is still in `spec`, toLogSpectrum uses `work`)
        toLogSpectrum(ce, env);
        toLogSpectrum(cf, fine);

        // 9. shift the envelope, re-convolve, keep A's phase
        const float inv = 1.f / std::max(0.01f, p.ratio), ceiling = maxL + 1.5f + 3.f * p.resonance;
        for (int k = 0; k < bins; ++k) {
            const float src = (float) k * inv;
            const int i0 = (int) src;
            const float e = i0 >= bins - 1 ? env[(size_t) (bins - 1)]
                          : env[(size_t) i0] + (env[(size_t) (i0 + 1)] - env[(size_t) i0]) * (src - (float) i0);
            shiftedEnv[(size_t) k] = e;
            const float mag = std::exp(std::min(e + fine[(size_t) k], ceiling));
            float& re = spec[(size_t) (2 * k)]; float& im = spec[(size_t) (2 * k + 1)];
            const float m = std::sqrt(re * re + im * im);
            if (m > 1.0e-12f) { const float s = mag / m; re *= s; im *= s; } else { re = im = 0.f; }
        }

        // 10. synthesis + overlap-add
        fft->performRealOnlyInverseTransform(spec.data());
        constexpr float norm = 2.f / 3.f;
        for (int i = 0; i < N; ++i) outQ[(size_t) ((outPos + i) & (N - 1))] += spec[(size_t) i] * win[(size_t) i] * norm;

        if (snap != nullptr) {
            const juce::SpinLock::ScopedTryLockType sl(snap->lock);
            if (sl.isLocked() && (int) snap->logMag.size() >= bins) {
                std::copy(logMag.begin(), logMag.end(), snap->logMag.begin());
                std::copy(env.begin(), env.end(), snap->env.begin());
                std::copy(shiftedEnv.begin(), shiftedEnv.end(), snap->shifted.begin());
                snap->hasB = useB;
                if (useB) { toLogSpectrum(ceB, envB); std::copy(envB.begin(), envB.end(), snap->envB.begin()); }
                snap->bins = bins; snap->sampleRate = p.sampleRate;
                snap->cutoffMs = (float) (smoothedCut * 1000.0 / p.sampleRate);
                snap->pitchHz = period > 0 ? (float) (p.sampleRate / period) : 0.f;
                snap->bPresence = presence;
                snap->fresh = true;
            }
        }
    }

    void toLogSpectrum(const std::vector<float>& c, std::vector<float>& out) {
        std::copy(c.begin(), c.end(), work.begin());
        std::fill(work.begin() + N, work.end(), 0.f);
        fft->performRealOnlyForwardTransform(work.data(), true);
        for (int k = 0; k < bins; ++k) out[(size_t) k] = work[(size_t) (2 * k)]; // even input: imaginary part is ~0
    }

    static constexpr float kVoicing = 0.06f;
    static constexpr float kMaxResonance = 7.f; // peak gain 1 + 7 = 8x on the cepstral coefficients (+18 dB)
    int order = 11, N = 2048, H = 512, bins = 1025;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> win, inRing, inRingB, outQ, spec, work, ceps, cepsB, ce, ceB, cf,
                       logMag, env, envB, fine, shiftedEnv, lifter, envLifter;
    int inPos = 0, outPos = 0, hop = 0, period = 0;
    float smoothedCut = -1.f, presence = 0.f;
};

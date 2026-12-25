// QueMorph: a morph between two sounds, A (main input) and B (sidechain). Same sound code as Rice's own QueSlide. DSP notes: SlideEngine.h
#include "../Shared/QueWindow.h"
#include <juce_dsp/juce_dsp.h>
#include "SlideEngine.h"
#include "TransientLayer.h"

namespace {
// Resolution: highs window 2^(kResOrder0 + i); lows window 2048 always. Latency 8192 + fast layer at every size.
constexpr int kResOrder0 = 10, kNumRes = 4, kResDefault = 2;   // highs 1024 ... 8192; default 4096
constexpr int kMaxLat = slide::kN + trans::kLatency;

juce::AudioProcessorValueTreeState::ParameterLayout makeLayout() {
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    auto fmt = [] (const char* unit, int dec) {
        return AudioParameterFloatAttributes().withStringFromValueFunction([unit, dec] (float v, int) { return String(v, dec) + " " + unit; });
    };
    auto fl = [&] (const char* id, const char* name, float lo, float hi, float def, AudioParameterFloatAttributes a, float skewCentre = 0.f) {
        NormalisableRange<float> r(lo, hi, 0.01f); if (skewCentre > 0.f) r.setSkewForCentre(skewCentre);
        l.add(std::make_unique<AudioParameterFloat>(ParameterID{id, 1}, name, r, def, a));
    };
    auto bo = [&] (const char* id, const char* name) { l.add(std::make_unique<AudioParameterBool>(ParameterID{id, 1}, name, false)); };
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"res", 1}, "Resolution",
          StringArray { "Highs 1024", "Highs 2048", "Highs 4096", "Highs 8192" }, kResDefault));

    fl("ratio", "Morph", 0.f, 100.f, 50.f, fmt("%", 1));
    fl("formAB", "Formant A/B", 0.f, 100.f, 100.f, fmt("%", 0)); // 0 = A's formants, 100 = B's (as far as Morph goes)
    fl("dynAB", "Dynamics A/B", 0.f, 100.f, 100.f, fmt("%", 0)); // 0 = A's dynamics, 100 = B's (as far as Morph goes)
    fl("cutoff", "Cutoff", 0.2f, 15.f, 1.5f, fmt("ms", 2), 2.f);
    fl("harm", "Harmonics", 0.f, 200.f, 100.f, fmt("%", 0));
    fl("noise", "Noise", 0.f, 200.f, 100.f, fmt("%", 0));
    fl("aAttack", "A Attack", 0.f, 500.f, 0.f, fmt("ms", 0), 50.f);
    fl("aRelease", "A Release", 0.f, 2000.f, 0.f, fmt("ms", 0), 200.f);
    fl("bAttack", "B Attack", 0.f, 500.f, 0.f, fmt("ms", 0), 50.f);
    fl("bRelease", "B Release", 0.f, 2000.f, 0.f, fmt("ms", 0), 200.f);
    fl("bGate", "B Gate", -100.f, 0.f, -70.f, fmt("dB", 1));
    fl("dryA", "Dry A", 0.f, 100.f, 0.f, fmt("%", 0));
    fl("dryB", "Dry B", 0.f, 100.f, 0.f, fmt("%", 0));
    fl("wet", "Wet", 0.f, 100.f, 100.f, fmt("%", 0));
    fl("output", "Output", -24.f, 12.f, 0.f, fmt("dB", 1));
    bo("swapAB", "Swap A and B"); bo("lrEnc", "LR Encoding"); bo("mainOnly", "Main Input Only");
    bo("soloA", "Solo A"); bo("soloB", "Solo B");
    return l;
}

struct DelayLine { // delay of len samples (up to kMaxLat), set without allocating
    std::array<float, kMaxLat> buf {}; int pos = 0, len = 1;
    void setLength(int n) { len = juce::jlimit(1, kMaxLat, n); clear(); }
    void clear() { std::fill(buf.begin(), buf.begin() + len, 0.f); pos = 0; }
    float process(float x) { const float y = buf[(size_t) pos]; buf[(size_t) pos] = x; if (++pos >= len) pos = 0; return y; }
};
}

class QueMorphProcessor : public juce::AudioProcessor {
public:
    QueMorphProcessor()
        : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                          .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                                          .withInput("Sidechain", juce::AudioChannelSet::stereo(), true)),
          apvts(*this, nullptr, "QUEMORPH", makeLayout()) {
        for (auto* prm : getParameters())
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*>(prm))
                raw[rp->getParameterID().toStdString()] = apvts.getRawParameterValue(rp->getParameterID());
    }

    const juce::String getName() const override { return "QueMorph"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    bool isBusesLayoutSupported(const BusesLayout& l) const override {
        const auto out = l.getMainOutputChannelSet();
        if (!((out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo()) && out == l.getMainInputChannelSet())) return false;
        if (l.inputBuses.size() > 1) {
            const auto sc = l.getChannelSet(true, 1);
            return sc.isDisabled() || sc == juce::AudioChannelSet::mono() || sc == juce::AudioChannelSet::stereo();
        }
        return true;
    }

    void prepareToPlay(double sr, int) override {
        sampleRate = sr;
        for (int r = 0; r < kNumRes; ++r) for (auto& e : eng[r]) e.prepare(sr, kResOrder0 + r);
        for (auto& t : tl) t.prepare(slide::kN, kMaxLat);
        curRes = -1; useRes((int) v("res"));
        for (auto* s : { &wetSm, &dryASm, &dryBSm, &gainSm }) s->reset(sr, 0.05);
        wetSm.setCurrentAndTargetValue(v("wet") / 100.f);
        dryASm.setCurrentAndTargetValue(v("dryA") / 100.f);
        dryBSm.setCurrentAndTargetValue(v("dryB") / 100.f);
        gainSm.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(v("output")));
    }
    // switch the engine pair; every delay follows, and the host is told the new latency
    void useRes(int r) {
        r = juce::jlimit(0, kNumRes - 1, r);
        if (r == curRes) return;
        curRes = r;
        const int el = eng[r][0].latency();
        for (auto& e : eng[r]) e.reset();
        for (auto& t : tl) t.setAlign(el);
        for (auto* set : { dryDA, dryDB }) for (int c = 0; c < 2; ++c) set[c].setLength(el + trans::kLatency);
        setLatencySamples(el + trans::kLatency);
    }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        juce::ScopedNoDenormals nd;
        auto main = getBusBuffer(buffer, false, 0);
        const int numCh = juce::jmin(main.getNumChannels(), getMainBusNumInputChannels()), n = buffer.getNumSamples();
        if (numCh == 0) return;

        const float* scL = nullptr; const float* scR = nullptr;
        if (getBusCount(true) > 1)
            if (auto* bus = getBus(true, 1); bus != nullptr && bus->isEnabled()) {
                auto sc = getBusBuffer(buffer, true, 1);
                if (sc.getNumChannels() > 0) { scL = sc.getReadPointer(0); scR = sc.getNumChannels() > 1 ? sc.getReadPointer(1) : scL; }
            }

        useRes((int) v("res"));
        SlideEngine::Params pm;
        pm.sampleRate = sampleRate;
        const float morph = v("ratio") / 100.f;
        pm.ratio = morph * v("formAB") / 100.f; // Morph is the master: each A/B knob sets how far it reaches
        pm.cutoffSamples = (float) (v("cutoff") * sampleRate / 1000.0);
        pm.harmLevel = v("harm") / 100.f; pm.noiseLevel = v("noise") / 100.f;
        pm.bGateDb = v("bGate");
        pm.soloA = v("soloA") > 0.5f; pm.soloB = !pm.soloA && v("soloB") > 0.5f;
        pm.attackAms = v("aAttack"); pm.releaseAms = v("aRelease"); pm.attackBms = v("bAttack"); pm.releaseBms = v("bRelease");
        TransientLayer::Params tp;
        tp.ratio = morph * v("dynAB") / 100.f; tp.bGateDb = pm.bGateDb; tp.bypass = pm.soloA || pm.soloB; tp.sampleRate = sampleRate;
        tp.attackAms = pm.attackAms; tp.releaseAms = pm.releaseAms; tp.attackBms = pm.attackBms; tp.releaseBms = pm.releaseBms;

        const bool lr = v("lrEnc") > 0.5f && numCh > 1, mainOnly = v("mainOnly") > 0.5f, swap = v("swapAB") > 0.5f;
        wetSm.setTargetValue(v("wet") / 100.f);
        dryASm.setTargetValue(v("dryA") / 100.f);
        dryBSm.setTargetValue(v("dryB") / 100.f);
        gainSm.setTargetValue(juce::Decibels::decibelsToGain(v("output")));

        auto* L = main.getWritePointer(0);
        auto* R = numCh > 1 ? main.getWritePointer(1) : nullptr;
        const int chans = (R != nullptr && !lr) ? 2 : 1;
        for (int i = 0; i < n; ++i) {
            const float wet = wetSm.getNextValue(), da = dryASm.getNextValue(), db = dryBSm.getNextValue(), g = gainSm.getNextValue();
            const float xl = L[i], xr = R != nullptr ? R[i] : xl;
            const float bl = scL != nullptr ? scL[i] : 0.f, br = scR != nullptr ? scR[i] : 0.f;
            float a[2], b[2];
            if (lr) { a[0] = xl; b[0] = xr; }
            else if (chans == 2) { a[0] = xl; a[1] = xr; b[0] = mainOnly ? xl : bl; b[1] = mainOnly ? xr : br; }
            else { a[0] = xl; b[0] = mainOnly ? xl : 0.5f * (bl + br); }
            float out[2] {};
            for (int c = 0; c < chans; ++c) {
                if (swap) std::swap(a[c], b[c]);
                const float dA = dryDA[c].process(a[c]), dB = dryDB[c].process(b[c]);
                const float y = tl[c].process(eng[curRes][c].process(a[c], b[c], pm, c == 0 ? &snapshot : nullptr), a[c], b[c], tp);
                out[c] = g * (wet * y + da * dA + db * dB);
            }
            L[i] = out[0];
            if (R != nullptr) R[i] = chans == 2 ? out[1] : out[0];
        }
        for (int c = numCh; c < main.getNumChannels(); ++c) main.clear(c, 0, n);
    }

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    void getStateInformation(juce::MemoryBlock& dest) override {
        if (auto xml = apvts.copyState().createXml()) copyXmlToBinary(*xml, dest);
    }
    void setStateInformation(const void* data, int size) override {
        if (auto xml = getXmlFromBinary(data, size))
            if (xml->hasTagName(apvts.state.getType())) apvts.replaceState(juce::ValueTree::fromXml(*xml));
    }

    juce::AudioProcessorValueTreeState apvts;
    SlideSnapshot snapshot;

private:
    float v(const std::string& id) const { const auto it = raw.find(id); return it != raw.end() ? it->second->load() : 0.f; }
    std::map<std::string, std::atomic<float>*> raw;
    SlideEngine eng[kNumRes][2];
    int curRes = -1;
    TransientLayer tl[2];
    DelayLine dryDA[2], dryDB[2];
    juce::SmoothedValue<float> wetSm, dryASm, dryBSm, gainSm;
    double sampleRate = 44100.0;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(QueMorphProcessor)
};

//==============================================================================
// Tones are rods, noise is dust; both cross over together with Morph, as on the website.
class MorphView : public que::View {
public:
    explicit MorphView(QueMorphProcessor& p) : snap(p.snapshot), morph(*p.apvts.getRawParameterValue("ratio")) {
        juce::Random r(7); for (auto& d : dust) d = { r.nextFloat(), r.nextFloat(), r.nextFloat() };
    }
    bool update() override {
        const float v = morph.load() / 100.f; const bool moved = std::abs(v - ratio) > 0.002f; ratio = v;
        const juce::SpinLock::ScopedLockType sl(snap.lock);
        if (!snap.fresh) return moved;
        snap.fresh = false; have = true;
        std::copy(snap.envA, snap.envA + slide::kGrid, envA); std::copy(snap.envB, snap.envB + slide::kGrid, envB);
        std::copy(snap.envM, snap.envM + slide::kGrid, envM); std::copy(snap.gridHz, snap.gridHz + slide::kGrid, hz);
        n = snap.nPeaks; std::copy(snap.peakHz, snap.peakHz + n, peaks); level = snap.presenceB; cutoff = snap.cutoffMs;
        bands.follow([this] (float lo, float hi) { return que::highest(envM, slide::kGrid, lo, hi, [this] (int i) { return hz[i]; }); });
        std::array<bool, que::kBands> tone {};
        for (int i = 0; i < n; ++i) { const int b = que::Bands::at(peaks[i]); if (b >= 0 && b < que::kBands) tone[(size_t) b] = true; }
        for (size_t b = 0; b < que::kBands; ++b) rods[b] += ((tone[b] ? 1.f : 0.12f) - rods[b]) * 0.25f;
        float t0 = -200.f; for (auto* e : { envA, envB, envM }) t0 = std::max(t0, *std::max_element(e, e + slide::kGrid) * que::Plot::kToDb);
        top = std::max(t0 + 6.f, top - 1.f);
        return true;
    }
    void drawing(juce::Graphics& g, float W, float H) override {
        auto ease = [] (float x) { x = juce::jlimit(0.f, 1.f, x); return x * x * (3.f - 2.f * x); };
        const auto c = bands.sounds() ? que::lime : que::bone;
        std::array<juce::Path, 4> specks;
        for (size_t i = 0; i < dust.size(); ++i) {
            const auto& q = dust[i]; const float b = std::floor(q[1] * que::kBands), a = bands[(int) b], fi = (float) i;
            const float x = W * (0.02f + ease(ratio * 1.5f - q[2] * 0.5f) * 0.68f + q[0] * 0.24f) + std::sin(t * 2.f + fi) * a * 10.f;
            const float y = H * (0.97f - b / que::kBands * 0.94f) + std::cos(t * 3.f + fi * 2.f) * a * 8.f, r = 0.7f + a * 1.6f;
            specks[(size_t) juce::jlimit(0, 3, (int) (a * 4.f))].addEllipse(x - r, y - r, r * 2.f, r * 2.f);
        }
        for (size_t i = 0; i < 4; ++i) { g.setColour(que::purple.withAlpha(0.35f + 0.21f * (float) i)); g.fillPath(specks[i]); }
        for (int k = 0; k < que::kBands; ++k) {
            const float s = bands[k], p = rods[(size_t) k] * s, at = ease(ratio * 1.5f - (float) k / que::kBands * 0.5f), x = W * (0.02f + at * 0.68f), y = H * (0.97f - (float) k / que::kBands * 0.94f);
            const float w = 1.f + p * 2.6f; g.setColour(c.withAlpha(juce::jlimit(0.f, 1.f, 0.2f + p * 0.6f + s * 0.25f)));
            g.fillRect(x, y - w * 0.5f, 2.f + W * 0.26f * juce::jmin(1.f, p * 0.75f + s * 0.3f), w);
        }
    }
    void plot(juce::Graphics& g, juce::Rectangle<int> r) override {
        const auto words = r.removeFromTop(18); que::Plot p { r.toFloat(), top }; p.frame(g);
        que::Plot::words(g, words, { { "FIRST", que::purple }, { "SECOND", que::bone }, { "NEITHER", que::lime } },
                         juce::String(n) + " MOUTHS   " + juce::String(juce::roundToInt(level * 100.f)) + " PRESENT   " + juce::String(cutoff, 2) + " THICK");
        if (!have) return;
        auto draw = [&] (const float* e, juce::Colour c, float w) { g.setColour(c); g.strokePath(p.curve(e, slide::kGrid, [this] (int i) { return hz[i]; }), juce::PathStrokeType(w)); };
        draw(envA, que::purple, 1.5f); draw(envB, que::bone.withAlpha(0.7f), 1.5f); draw(envM, que::lime, 2.f);
        g.setColour(que::purple); for (int i = 0; i < n; ++i) if (peaks[i] > que::kLo && peaks[i] < que::kHi) g.fillRect(p.x(peaks[i]) - 0.5f, p.r.getY() + 4.f, 1.f, 10.f);
    }

private:
    SlideSnapshot& snap; std::atomic<float>& morph;
    std::array<std::array<float, 3>, 520> dust {}; std::array<float, que::kBands> rods {}; que::Bands bands;
    float envA[slide::kGrid] {}, envB[slide::kGrid] {}, envM[slide::kGrid] {}, hz[slide::kGrid] {}, peaks[slide::kMarks] {};
    float ratio = 0.f, level = 0.f, cutoff = 0.f, top = 0.f; int n = 0; bool have = false;
};

juce::AudioProcessorEditor* QueMorphProcessor::createEditor() {
    return new que::Window(*this, apvts, { "QueMorph",
        { "Two sounds go in. One comes out.", "Neither of them agreed to this.", "Do not ask which one is speaking.", "The drums remember the choir.", "It was never one sound." },
        { "ratio", "Become", "become" },
        { { { "Likeness", { { "formAB", "Face", "face" }, { "dynAB", "Pulse", "pulse" }, { "cutoff", "Blur", "blur" } } }, { "Remains", { { "harm", "Bone", "bone" }, { "noise", "Dust", "dust" } } },
            { "Daylight", { { "wet", "Belief", "belief" }, { "output", "Shout", "shout" } } } },
          { { "The one who speaks", { { "aAttack", "Wake", "wake" }, { "aRelease", "Let go", "letgo" }, { "dryA", "Before", "before" } } },
            { "The one who listens", { { "bAttack", "Knock", "knock" }, { "bRelease", "Linger", "linger" }, { "bGate", "Door", "door" }, { "dryB", "Witness", "witness" } } } } },
        { { "swapAB", "Trade places" }, { "lrEnc", "Split ears" }, { "mainOnly", "Nobody else" }, { "soloA", "The first" }, { "soloB", "The second" } },
        { { "res", "Eyes", { "Squint", "Open", "Stare", "Never blink" } } }, 900, 620 },
        std::make_unique<MorphView>(*this));
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new QueMorphProcessor(); }

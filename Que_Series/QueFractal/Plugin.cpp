// QueFractal: a filter that grows new harmonics out of the ones a sound has. Same sound code as Rice's own QueFractal. DSP notes: FractalEngine.h
#include "../Shared/QueWindow.h"
#include <juce_dsp/juce_dsp.h>
#include "FractalEngine.h"

namespace {
constexpr int kMaxN = 8192;

juce::AudioProcessorValueTreeState::ParameterLayout makeLayout() {
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    NormalisableRange<float> spread(1.5f, 8.f, 0.001f); spread.setSkewForCentre(3.f);
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"spread", 1}, "Spread", spread, 3.f,
                                                AudioParameterFloatAttributes().withStringFromValueFunction([] (float v, int) { return String(v, 2) + " x"; })));
    l.add(std::make_unique<AudioParameterInt>(ParameterID{"recursions", 1}, "Recursions", 1, FractalEngine::kMaxRecursions, 2));
    auto pct = AudioParameterFloatAttributes().withStringFromValueFunction([] (float v, int) { return String(v, 0) + " %"; });
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"amount", 1}, "Amount", NormalisableRange<float>(0.f, 100.f, 0.1f), 100.f, pct));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"shape", 1}, "Shape", NormalisableRange<float>(0.f, 100.f, 0.1f), 100.f, pct));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"filter", 1}, "Filter", NormalisableRange<float>(0.f, 100.f, 0.1f), 0.f, pct));
    // Mix 0 = your sound (through Filter), 100 = only the added fractal harmonics
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"mix", 1}, "Mix", NormalisableRange<float>(0.f, 100.f, 0.1f), 50.f, pct));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"output", 1}, "Output", NormalisableRange<float>(-24.f, 12.f, 0.1f), 0.f,
                                                AudioParameterFloatAttributes().withStringFromValueFunction([] (float v, int) { return String(v, 1) + " dB"; })));
    return l;
}

struct DelayLine { // fixed-size ring, delay d in 1 .. kMaxN
    std::array<float, kMaxN> buf {}; int pos = 0;
    void clear() { buf.fill(0.f); pos = 0; }
    float process(float x, int d) {
        float y;
        if (d >= kMaxN) { y = buf[(size_t) pos]; buf[(size_t) pos] = x; }
        else { buf[(size_t) pos] = x; y = buf[(size_t) ((pos - d + kMaxN) & (kMaxN - 1))]; }
        pos = (pos + 1) & (kMaxN - 1);
        return y;
    }
};
}

class QueFractalProcessor : public juce::AudioProcessor {
public:
    QueFractalProcessor()
        : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                          .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          apvts(*this, nullptr, "QUEFRACTAL", makeLayout()) {
        spread = apvts.getRawParameterValue("spread"); recursions = apvts.getRawParameterValue("recursions");
        amount = apvts.getRawParameterValue("amount"); shape = apvts.getRawParameterValue("shape");
        filter = apvts.getRawParameterValue("filter"); mix = apvts.getRawParameterValue("mix"); output = apvts.getRawParameterValue("output");
        snapshot.allocate(kMaxN / 2 + 1, FractalEngine::kMaxPartials);
    }

    const juce::String getName() const override { return "QueFractal"; }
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
        return (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo()) && out == l.getMainInputChannelSet();
    }

    void prepareToPlay(double sr, int) override {
        sampleRate = sr;
        engine.prepare(sr > 50000.0 ? 13 : 12); // ~85 ms window at 48k and at 96k
        for (auto& d : sideDelay) d.clear();
        mixSm.reset(sr, 0.05); mixSm.setCurrentAndTargetValue(mix->load() / 100.f);
        gainSm.reset(sr, 0.05); gainSm.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(output->load()));
        setLatencySamples(engine.size());
    }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        juce::ScopedNoDenormals nd;
        const int numCh = juce::jmin(buffer.getNumChannels(), getMainBusNumInputChannels()), n = buffer.getNumSamples();
        if (numCh == 0) return;
        FractalEngine::Params p;
        p.sampleRate = sampleRate;
        p.spread = spread->load(); p.recursions = (int) std::lround(recursions->load());
        p.amount = amount->load() / 100.f; p.shape = shape->load() / 100.f; p.filter = filter->load() / 100.f;
        mixSm.setTargetValue(mix->load() / 100.f);
        gainSm.setTargetValue(juce::Decibels::decibelsToGain(output->load()));
        const int N = engine.size();

        auto* L = buffer.getWritePointer(0);
        auto* R = numCh > 1 ? buffer.getWritePointer(1) : nullptr;
        for (int i = 0; i < n; ++i) {
            const float wm = mixSm.getNextValue(), g = gainSm.getNextValue();
            float added = 0.f;
            if (R == nullptr) {
                const float m = engine.process(L[i], p, &snapshot, added);
                L[i] = g * ((1.f - wm) * m + wm * added);
            } else {
                const float xl = L[i], xr = R[i];
                const float s = sideDelay[0].process(0.5f * (xl - xr), N);
                const float m = engine.process(0.5f * (xl + xr), p, &snapshot, added); // analysis + copies on Mid, Side stays dry
                L[i] = g * ((1.f - wm) * (m + s) + wm * added);
                R[i] = g * ((1.f - wm) * (m - s) + wm * added);
            }
        }
        for (int c = numCh; c < buffer.getNumChannels(); ++c) buffer.clear(c, 0, n);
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
    FractalSnapshot snapshot;

private:
    std::atomic<float>* spread {}; std::atomic<float>* recursions {}; std::atomic<float>* amount {};
    std::atomic<float>* shape {}; std::atomic<float>* filter {}; std::atomic<float>* mix {}; std::atomic<float>* output {};
    FractalEngine engine;
    DelayLine sideDelay[1];
    juce::SmoothedValue<float> mixSm, gainSm;
    double sampleRate = 48000.0;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(QueFractalProcessor)
};

//==============================================================================
// Every branch grows smaller copies of itself, one more round per Recursion, as on the website.
class FractalView : public que::View {
public:
    explicit FractalView(QueFractalProcessor& p) : snap(p.snapshot), recursions(*p.apvts.getRawParameterValue("recursions")) {}
    bool update() override {
        const int d = juce::roundToInt(recursions.load()) + 1; const bool moved = d != deep; deep = d;
        const juce::SpinLock::ScopedLockType sl(snap.lock);
        if (!snap.fresh) return moved;
        snap.fresh = false; bins = snap.bins; binHz = snap.binHz; f0 = snap.f0;
        logMag.assign(snap.logMag.begin(), snap.logMag.begin() + bins); env.assign(snap.env.begin(), snap.env.begin() + bins);
        freq.assign(snap.freq.begin(), snap.freq.begin() + snap.count); amp.assign(snap.amp.begin(), snap.amp.begin() + snap.count);
        bands.follow([this] (float lo, float hi) { return que::highest(logMag.data(), bins, lo, hi, [this] (int i) { return (float) i * binHz; }); });
        top = std::max(*std::max_element(logMag.begin(), logMag.end()) * que::Plot::kToDb + 6.f, top - 1.f);
        return true;
    }
    void drawing(juce::Graphics& g, float W, float H) override {
        for (auto& d : branches) for (auto& p : d) p.clear();
        for (auto& p : tips) p.clear();
        const float len = juce::jmin(W, H) * (0.17f + bands.mean(0, que::kBands) * 0.05f);
        for (int q = 0; q < 3; ++q) grow(W / 2, H / 2, (float) q * 2.f * que::kPi / 3.f - que::kPi / 2.f + t * 0.05f, len, 1, q + 1);
        const bool on = bands.sounds();
        for (int d = 1; d <= deep; ++d) for (int a = 0; a < kShades; ++a)
            line(g, branches[(size_t) d][(size_t) a], on && d == deep ? que::lime : que::purple, juce::jmax(1.f, 5.f - (float) d * 0.8f), 0.45f + ((float) a + 0.5f) / kShades * 0.55f);
        for (int a = 0; a < kShades; ++a) { g.setColour((on ? que::lime : que::bone).withAlpha(0.3f + ((float) a + 0.5f) / kShades * 0.7f)); g.fillPath(tips[(size_t) a]); }
    }
    void plot(juce::Graphics& g, juce::Rectangle<int> r) override {
        const auto words = r.removeFromTop(18); que::Plot p { r.toFloat(), top, 96.f }; p.frame(g);
        que::Plot::words(g, words, { { "WHAT CAME IN", que::bone.withAlpha(0.6f) }, { "MOTHER", que::purple }, { "OFFSPRING", que::lime } }, f0 > 0.f ? juce::String(f0, 1) + " ALIVE   " + juce::String((int) freq.size()) + " BORN" : juce::String());
        if (bins < 2) return;
        const float scale = 20.f * std::log10((float) ((bins - 1) * 2) / 4.f); // a partial's level on the scale of the spectrum (Hann peak = a * N / 4)
        g.setColour(que::lime.withAlpha(0.6f));
        for (size_t i = 0; i < freq.size(); ++i) if (freq[i] > que::kLo && freq[i] < que::kHi) { const float y = p.y(20.f * std::log10(amp[i] + 1.0e-9f) + scale); g.fillRect(p.x(freq[i]) - 0.5f, y, 1.f, p.r.getBottom() - y); }
        auto draw = [&] (const std::vector<float>& v, juce::Colour c, float w) { g.setColour(c); g.strokePath(p.curve(v.data(), bins, [this] (int i) { return (float) i * binHz; }), juce::PathStrokeType(w)); };
        draw(logMag, que::bone.withAlpha(0.45f), 1.f); if (f0 > 0.f) draw(env, que::purple, 2.f);
    }

private:
    static constexpr int kShades = 4;
    void grow(float x, float y, float a, float len, int d, int n) {
        const float b = bands[(n * 7 + d * 5) % que::kBands], x2 = x + std::cos(a) * len, y2 = y + std::sin(a) * len;
        const auto shade = (size_t) juce::jlimit(0, kShades - 1, (int) (b * kShades));
        auto& p = branches[(size_t) d][shade]; p.startNewSubPath(x, y); p.lineTo(x2, y2);
        if (d == deep) { const float r = (1.f + b * 3.f) * (d > 5 ? 0.6f : 1.f); if (d > 5) tips[shade].addRectangle(x2 - r, y2 - r, r * 2.f, r * 2.f); else tips[shade].addEllipse(x2 - r, y2 - r, r * 2.f, r * 2.f); return; }
        for (int i = -1; i < 2; ++i) { const float at = i ? 1.f : 0.98f; grow(x + (x2 - x) * at, y + (y2 - y) * at, a + (float) i * (0.62f + b * 0.35f + std::sin(t * 0.8f + (float) d) * 0.05f), len * (i ? 0.56f : 0.6f) * (0.86f + b * 0.4f), d + 1, n * 3 + i + 1); }
    }
    FractalSnapshot& snap; std::atomic<float>& recursions; que::Bands bands; std::vector<float> logMag, env, freq, amp;
    std::array<std::array<juce::Path, kShades>, FractalEngine::kMaxRecursions + 2> branches; std::array<juce::Path, kShades> tips;
    int bins = 0, deep = 1; float binHz = 1.f, f0 = 0.f, top = 0.f;
};

juce::AudioProcessorEditor* QueFractalProcessor::createEditor() {
    return new que::Window(*this, apvts, { "QueFractal",
        { "It grows.", "Do not leave it running.", "Every branch remembers the root.", "It was smaller this morning.", "Cut it and there are two." },
        { "recursions", "Again", "again" },
        { { { "Offspring", { { "spread", "Elbows", "elbows" }, { "amount", "Hunger", "hunger" }, { "shape", "Mother", "mother" } } } },
          { { "Daylight", { { "filter", "Trunk", "trunk" }, { "mix", "Belief", "belief" }, { "output", "Shout", "shout" } } } } },
        {}, {}, 760, 560 }, std::make_unique<FractalView>(*this));
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new QueFractalProcessor(); }

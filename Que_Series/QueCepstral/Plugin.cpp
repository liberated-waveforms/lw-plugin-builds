// QueCepstral: a formant shifter for the middle and the sides. Same sound code as Rice's own Quefrency. DSP notes: CepstralEngine.h
#include "../Shared/QueWindow.h"
#include <juce_dsp/juce_dsp.h>
#include "CepstralEngine.h"

namespace {
constexpr int kMaxN = 4096, kMinOrder = 9, kNumRes = 4;

juce::AudioProcessorValueTreeState::ParameterLayout makeLayout() {
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    auto st = [] (float v, int) { return String(v, 2) + " st"; };
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"midShift", 1}, "Mid Shift", NormalisableRange<float>(-24.f, 24.f, 0.01f), 0.f,
                                                AudioParameterFloatAttributes().withStringFromValueFunction(st)));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"sideShift", 1}, "Side Shift", NormalisableRange<float>(-24.f, 24.f, 0.01f), 0.f,
                                                AudioParameterFloatAttributes().withStringFromValueFunction(st)));
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"link", 1}, "Link M/S", true));
    NormalisableRange<float> cut(0.2f, 15.f, 0.01f); cut.setSkewForCentre(2.f);
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"cutoff", 1}, "Cutoff", cut, 1.5f,
                                                AudioParameterFloatAttributes().withStringFromValueFunction([] (float v, int) { return String(v, 2) + " ms"; })));
    auto pct = AudioParameterFloatAttributes().withStringFromValueFunction([] (float v, int) { return String(v, 0) + " %"; });
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"resonance", 1}, "Resonance", NormalisableRange<float>(0.f, 100.f, 0.1f), 0.f, pct));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"morph", 1}, "Morph", NormalisableRange<float>(0.f, 100.f, 0.1f), 0.f, pct));
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"swapAB", 1}, "Swap A and B", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"followPitch", 1}, "Follow Pitch", false));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"resolution", 1}, "Resolution", StringArray{"512", "1024", "2048", "4096"}, 2));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"gate", 1}, "Cepstral Gate", NormalisableRange<float>(-60.f, 0.f, 0.1f), -60.f,
                                                AudioParameterFloatAttributes().withStringFromValueFunction([] (float v, int) { return v <= -60.f ? String("Off") : String(v, 1) + " dB"; })));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"mix", 1}, "Mix", NormalisableRange<float>(0.f, 100.f, 0.1f), 100.f,
                                                AudioParameterFloatAttributes().withStringFromValueFunction([] (float v, int) { return String(v, 0) + " %"; })));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID{"output", 1}, "Output", NormalisableRange<float>(-24.f, 12.f, 0.1f), 0.f,
                                                AudioParameterFloatAttributes().withStringFromValueFunction([] (float v, int) { return String(v, 1) + " dB"; })));
    return l;
}

struct DelayLine { // fixed-size ring, delay set per call
    std::array<float, kMaxN> buf {}; int pos = 0;
    void clear() { buf.fill(0.f); pos = 0; }
    float process(float x, int d) { // 0 <= d <= kMaxN
        float y;
        if (d >= kMaxN) { y = buf[(size_t) pos]; buf[(size_t) pos] = x; }
        else { buf[(size_t) pos] = x; y = buf[(size_t) ((pos - d + kMaxN) & (kMaxN - 1))]; }
        pos = (pos + 1) & (kMaxN - 1);
        return y;
    }
};
}

class QueCepstralProcessor : public juce::AudioProcessor {
public:
    QueCepstralProcessor()
        : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                          .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                                          .withInput("Sidechain", juce::AudioChannelSet::stereo(), true)),
          apvts(*this, nullptr, "QUECEPSTRAL", makeLayout()) {
        midShift = apvts.getRawParameterValue("midShift"); sideShift = apvts.getRawParameterValue("sideShift");
        link = apvts.getRawParameterValue("link"); cutoff = apvts.getRawParameterValue("cutoff");
        follow = apvts.getRawParameterValue("followPitch"); resolution = apvts.getRawParameterValue("resolution");
        resonance = apvts.getRawParameterValue("resonance"); morph = apvts.getRawParameterValue("morph");
        swapAB = apvts.getRawParameterValue("swapAB");
        gate = apvts.getRawParameterValue("gate"); mix = apvts.getRawParameterValue("mix"); output = apvts.getRawParameterValue("output");
        snapshot.allocate(kMaxN / 2 + 1);
    }

    const juce::String getName() const override { return "QueCepstral"; }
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
        if (l.inputBuses.size() > 1) { // sidechain: off, mono or stereo
            const auto sc = l.getChannelSet(true, 1);
            return sc.isDisabled() || sc == juce::AudioChannelSet::mono() || sc == juce::AudioChannelSet::stereo();
        }
        return true;
    }

    void prepareToPlay(double sr, int) override {
        sampleRate = sr;
        for (int r = 0; r < kNumRes; ++r) { midEng[r].prepare(kMinOrder + r); sideEng[r].prepare(kMinOrder + r); }
        for (auto& d : dryDelay) d.clear();
        currentRes = (int) resolution->load();
        mixSm.reset(sr, 0.05); mixSm.setCurrentAndTargetValue(mix->load() / 100.f);
        gainSm.reset(sr, 0.05); gainSm.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(output->load()));
        setLatencySamples(midEng[currentRes].size());
    }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        juce::ScopedNoDenormals nd;
        auto main = getBusBuffer(buffer, false, 0); // main in and out share these channels
        const int numCh = juce::jmin(main.getNumChannels(), getMainBusNumInputChannels()), n = buffer.getNumSamples();
        if (numCh == 0) return;

        // Sidechain: read it only when the host really gives us an active bus with channels.
        // (VST3 in Live: an unrouted sidechain can hold last block's output; AU always reports
        // the bus as connected, the engine's B-presence check covers that case.)
        const float* scL = nullptr; const float* scR = nullptr;
        if (getBusCount(true) > 1)
            if (auto* bus = getBus(true, 1); bus != nullptr && bus->isEnabled()) {
                auto sc = getBusBuffer(buffer, true, 1);
                if (sc.getNumChannels() > 0) { scL = sc.getReadPointer(0); scR = sc.getNumChannels() > 1 ? sc.getReadPointer(1) : scL; }
            }

        const int res = juce::jlimit(0, kNumRes - 1, (int) resolution->load());
        if (res != currentRes) { midEng[res].reset(); sideEng[res].reset(); currentRes = res; setLatencySamples(midEng[res].size()); }
        auto& me = midEng[res]; auto& se = sideEng[res];
        const int late = me.size(); // a lower Resolution also answers sooner, for playing or speaking through it
        const bool swap = swapAB->load() > 0.5f;

        CepstralEngine::Params pm, ps;
        pm.sampleRate = sampleRate; pm.cutoffSamples = (float) (cutoff->load() * sampleRate / 1000.0);
        pm.followPitch = follow->load() > 0.5f; pm.gateDb = gate->load();
        pm.resonance = resonance->load() / 100.f;
        pm.morph = scL != nullptr ? morph->load() / 100.f : 0.f;
        ps = pm;
        pm.ratio = std::pow(2.f, midShift->load() / 12.f);
        ps.ratio = std::pow(2.f, (link->load() > 0.5f ? midShift->load() : sideShift->load()) / 12.f);
        mixSm.setTargetValue(mix->load() / 100.f);
        gainSm.setTargetValue(juce::Decibels::decibelsToGain(output->load()));

        auto* L = main.getWritePointer(0);
        auto* R = numCh > 1 ? main.getWritePointer(1) : nullptr;
        for (int i = 0; i < n; ++i) {
            const float wm = mixSm.getNextValue(), g = gainSm.getNextValue();
            const float bl = scL != nullptr ? scL[i] : 0.f, br = scR != nullptr ? scR[i] : 0.f;
            if (R == nullptr) {
                const float x = L[i], b = 0.5f * (bl + br);
                const float dry = dryDelay[0].process(x, late);
                const float wet = me.process(swap ? b : x, swap ? x : b, pm, &snapshot);
                L[i] = g * (dry + wm * (wet - dry));
            } else {
                const float xl = L[i], xr = R[i];
                const float dl = dryDelay[0].process(xl, late), dr = dryDelay[1].process(xr, late);
                const float xm = 0.5f * (xl + xr), xs = 0.5f * (xl - xr), bm = 0.5f * (bl + br), bs = 0.5f * (bl - br);
                const float m = me.process(swap ? bm : xm, swap ? xm : bm, pm, &snapshot);
                const float s = se.process(swap ? bs : xs, swap ? xs : bs, ps, nullptr);
                L[i] = g * (dl + wm * ((m + s) - dl));
                R[i] = g * (dr + wm * ((m - s) - dr));
            }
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
    CepstralSnapshot snapshot;

private:
    std::atomic<float>* midShift {}; std::atomic<float>* sideShift {}; std::atomic<float>* link {};
    std::atomic<float>* cutoff {}; std::atomic<float>* follow {}; std::atomic<float>* resolution {};
    std::atomic<float>* gate {}; std::atomic<float>* mix {}; std::atomic<float>* output {};
    std::atomic<float>* resonance {}; std::atomic<float>* morph {}; std::atomic<float>* swapAB {};
    CepstralEngine midEng[kNumRes], sideEng[kNumRes];
    DelayLine dryDelay[2];
    juce::SmoothedValue<float> mixSm, gainSm;
    double sampleRate = 44100.0;
    int currentRes = 2;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(QueCepstralProcessor)
};

//==============================================================================
// A turned body whose outline is the sound, as on the website.
class CepstralView : public que::View {
public:
    explicit CepstralView(QueCepstralProcessor& p) : snap(p.snapshot) {}
    bool update() override {
        const juce::SpinLock::ScopedLockType sl(snap.lock);
        if (!snap.fresh) return false;
        snap.fresh = false; bins = snap.bins; binHz = (float) (snap.sampleRate / ((bins - 1) * 2)); cutoff = snap.cutoffMs; pitch = snap.pitchHz; hasB = snap.hasB; level = snap.bPresence;
        auto take = [this] (std::vector<float>& to, const std::vector<float>& from) { to.assign(from.begin(), from.begin() + bins); };
        take(logMag, snap.logMag); take(env, snap.env); take(shifted, snap.shifted); if (hasB) take(envB, snap.envB);
        bands.follow([this] (float lo, float hi) { return que::highest(shifted.data(), bins, lo, hi, [this] (int i) { return (float) i * binHz; }); });
        top = std::max(*std::max_element(logMag.begin(), logMag.end()) * que::Plot::kToDb + 6.f, top - 1.f);
        return true;
    }
    void drawing(juce::Graphics& g, float W, float H) override {
        const float turn = t * 0.7f, y0 = H * 0.08f, tall = H * 0.84f, wide = juce::jmin(W * 0.36f, H * 0.5f); constexpr int B = que::kBands;
        auto out = [&] (int i) { return wide * (0.12f + (bands[i - 1] + bands[i] * 2.f + bands[i + 1]) / 4.f * 1.1f); };
        auto y = [&] (int k) { return y0 + tall * (1.f - (float) k / (B - 1)); };
        for (int k = 0; k < B; k += 2) { juce::Path p; const float o = out(k); p.addEllipse(W / 2 - o, y(k) - o * 0.2f, o * 2.f, o * 0.4f); line(g, p, que::purple, 1.1f, 0.3f + bands[k] * 0.7f); }
        for (int m = 0; m < 14; ++m) {
            const float th = turn + (float) m / 14.f * 2.f * que::kPi, near = std::sin(th); juce::Path p;
            for (int k = 0; k < B; ++k) { const float px = W / 2 + std::cos(th) * out(k), py = y(k) + near * out(k) * 0.2f; if (k) p.lineTo(px, py); else p.startNewSubPath(px, py); }
            line(g, p, bands.sounds() && m < 7 ? que::lime : que::purple, near > 0.f ? 2.f : 1.f, near > 0.f ? 0.95f : 0.25f);
        }
    }
    void plot(juce::Graphics& g, juce::Rectangle<int> r) override {
        const auto words = r.removeFromTop(18); que::Plot p { r.toFloat(), top }; p.frame(g);
        const auto info = (hasB ? juce::String(juce::roundToInt(level * 100.f)) + " PRESENT   " : juce::String()) + (pitch > 0.f ? juce::String(pitch, 1) + " ALIVE   " : juce::String()) + juce::String(cutoff, 2) + " THICK";
        if (hasB) que::Plot::words(g, words, { { "BEFORE", que::purple }, { "AFTER", que::lime }, { "VISITOR", que::bone } }, info);
        else que::Plot::words(g, words, { { "BEFORE", que::purple }, { "AFTER", que::lime } }, info);
        if (bins < 2) return;
        auto draw = [&] (const std::vector<float>& v, juce::Colour c, float w) { g.setColour(c); g.strokePath(p.curve(v.data(), bins, [this] (int i) { return (float) i * binHz; }), juce::PathStrokeType(w)); };
        draw(logMag, que::bone.withAlpha(0.3f), 1.f); if (hasB) draw(envB, que::bone.withAlpha(0.7f), 1.5f);
        draw(env, que::purple, 2.f); draw(shifted, que::lime, 2.f);
    }

private:
    CepstralSnapshot& snap; que::Bands bands; std::vector<float> logMag, env, shifted, envB;
    int bins = 0; float binHz = 1.f, cutoff = 0.f, pitch = 0.f, level = 0.f, top = 0.f; bool hasB = false;
};

juce::AudioProcessorEditor* QueCepstralProcessor::createEditor() {
    return new que::Window(*this, apvts, { "QueCepstral",
        { "The note stays. The body doesn't.", "Same note. Someone else's throat.", "It opens the chest before it sings.", "You will not get the old one back.", "Something is wearing your voice." },
        { "midShift", "Throat", "throat" },
        { { { "Anatomy", { { "sideShift", "Shadow", "shadow" }, { "cutoff", "Blur", "blur" }, { "resonance", "Fever", "ring" }, { "gate", "Forget", "forget" } } } },
          { { "Visitor", { { "morph", "Possess", "possess" } } }, { "Daylight", { { "mix", "Belief", "belief" }, { "output", "Shout", "shout" } } } } },
        { { "link", "Tied together" }, { "followPitch", "Obey the note" }, { "swapAB", "Trade places" } },
        { { "resolution", "Eyes", { "Squint", "Open", "Stare", "Never blink" } } }, 760, 600 },
        std::make_unique<CepstralView>(*this));
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new QueCepstralProcessor(); }

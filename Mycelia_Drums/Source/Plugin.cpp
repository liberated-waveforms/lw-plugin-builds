// Mycelia — psytrance drum patterns from your own psy packs. Twelve slots in two parts: A, the groove (kick,
// bass, hats, clap, perc, fx), and B, FX and percussion (ethnic, toms, shaker, glitch, zap, sweep). Each slot
// plays one-shots on a step grid or a sliced loop; the dice pick new sounds and make new patterns.
#include <juce_audio_utils/juce_audio_utils.h>
#include "Export.h"
#include <deque>

namespace myc {

// ---- look ---------------------------------------------------------------------------------------------
const juce::Colour kBlack { 0xff000000 }, kBone { 0xfff5f5dc }, kPurple { 0xffb612e5 }, kLime { 0xffa3ff12 },
                   kPanel { 0xff0b0b0d }, kCell { 0xff16161a }, kCellHi { 0xff1d1d23 }, kLine { 0xff2c2c34 },
                   kDim { 0xff9a9886 };

inline juce::Font mono(float h, bool bold = false) {
    return juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), h, bold ? juce::Font::bold : juce::Font::plain));
}

class Look : public juce::LookAndFeel_V4 {
public:
    Look() {
        setColour(juce::ResizableWindow::backgroundColourId, kBlack);
        setColour(juce::TextButton::buttonColourId, kCell);
        setColour(juce::TextButton::buttonOnColourId, kPurple);
        setColour(juce::TextButton::textColourOffId, kBone);
        setColour(juce::TextButton::textColourOnId, kBone);
        setColour(juce::ComboBox::backgroundColourId, kCell);
        setColour(juce::ComboBox::textColourId, kBone);
        setColour(juce::ComboBox::outlineColourId, kLine);
        setColour(juce::ComboBox::arrowColourId, kPurple);
        setColour(juce::ComboBox::focusedOutlineColourId, kPurple);
        setColour(juce::PopupMenu::backgroundColourId, kPanel);
        setColour(juce::PopupMenu::textColourId, kBone);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, kPurple);
        setColour(juce::PopupMenu::highlightedTextColourId, kBone);
        setColour(juce::Slider::trackColourId, kPurple.withAlpha(0.55f));
        setColour(juce::Slider::textBoxTextColourId, kBone);
        setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        setColour(juce::Label::textColourId, kBone);
        setColour(juce::TooltipWindow::backgroundColourId, kPanel);
        setColour(juce::TooltipWindow::textColourId, kBone);
        setColour(juce::TooltipWindow::outlineColourId, kPurple);
    }
    juce::Font getTextButtonFont(juce::TextButton&, int) override { return mono(11.0f, true); }
    juce::Font getComboBoxFont(juce::ComboBox&) override { return mono(11.0f, true); }
    juce::Font getPopupMenuFont() override { return mono(13.0f); }
    juce::Font getLabelFont(juce::Label& l) override { return l.getFont(); }
    juce::Label* createSliderTextBox(juce::Slider& s) override {
        auto* l = LookAndFeel_V4::createSliderTextBox(s);
        l->setFont(mono(11.0f, true));
        return l;
    }
    void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour& bg, bool over, bool down) override {
        const auto r = b.getLocalBounds().toFloat().reduced(0.5f);
        auto c = bg;
        if (down) c = c.brighter(0.3f); else if (over) c = c.brighter(0.12f);
        g.setColour(c); g.fillRect(r);
        g.setColour(b.getToggleState() ? c.brighter(0.35f) : kLine); g.drawRect(r, 1.0f);
    }
    void drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box) override {
        g.setColour(box.findColour(juce::ComboBox::backgroundColourId)); g.fillRect(0, 0, w, h);
        g.setColour(box.findColour(juce::ComboBox::outlineColourId)); g.drawRect(0, 0, w, h, 1);
        juce::Path p;
        const float cx = (float) w - 9.0f, cy = (float) h * 0.5f;
        p.addTriangle(cx - 3.5f, cy - 2.0f, cx + 3.5f, cy - 2.0f, cx, cy + 2.5f);
        g.setColour(box.findColour(juce::ComboBox::arrowColourId)); g.fillPath(p);
    }
    void positionComboBoxText(juce::ComboBox& box, juce::Label& label) override {
        label.setBounds(1, 1, box.getWidth() - 16, box.getHeight() - 2);
        label.setFont(getComboBoxFont(box));
    }
    void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                          juce::Slider::SliderStyle style, juce::Slider& s) override {
        if (style != juce::Slider::LinearBar) { LookAndFeel_V4::drawLinearSlider(g, x, y, w, h, pos, minPos, maxPos, style, s); return; }
        g.setColour(kCell); g.fillRect(x, y, w, h);
        float from = (float) x;
        if (s.getComponentID() == "bipolar") from = (float) x + (float) w * (float) s.valueToProportionOfLength(0.0);
        g.setColour(s.findColour(juce::Slider::trackColourId));
        g.fillRect(juce::Rectangle<float>(std::min(from, pos), (float) y, std::max(1.0f, std::abs(pos - from)), (float) h));
        g.setColour(kLine); g.drawRect(x, y, w, h, 1);
    }
};

inline void styleLabel(juce::Label& l, float h, juce::Colour c, bool bold = false) {
    l.setFont(mono(h, bold));
    l.setColour(juce::Label::textColourId, c);
    l.setJustificationType(juce::Justification::centredLeft);
    l.setBorderSize(juce::BorderSize<int>(0, 2, 0, 2));
}
inline void barSlider(juce::Slider& s) {
    s.setSliderStyle(juce::Slider::LinearBar);
    s.setTextBoxStyle(juce::Slider::TextBoxLeft, true, 80, 20);
}
// The bar shows its name before the value ("VOL 0.0 dB"); the host still sees the plain value.
inline void prefix(juce::Slider& s, const juce::String& name) {
    auto own = s.textFromValueFunction;
    s.textFromValueFunction = [own, name] (double v) { return name + " " + (own ? own(v) : juce::String(v, 1)); };
    s.updateText();
}

// ---- parameters ---------------------------------------------------------------------------------------
constexpr double kPreviewBpm[kNumStyles] = { 138.0, 145.0, 150.0, 180.0, 145.0 };
constexpr int kBarChoices[4] = { 1, 2, 4, 8 };

inline juce::String paramId(int slot, const char* what) { return juce::String(slotName(slot)).toLowerCase() + "_" + what; }
inline juce::String partMuteId(int part) { return part == 0 ? "part_a_mute" : "part_b_mute"; }
inline juce::String niceName(int slot) {
    const auto n = juce::String(slotName(slot)).toLowerCase();
    return n.substring(0, 1).toUpperCase() + n.substring(1);
}

inline juce::AudioProcessorValueTreeState::ParameterLayout makeLayout() {
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    auto dbText = [] (float v, int) { return v <= -47.9f ? String("-inf dB") : String(v, 1) + " dB"; };
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "style", 1 }, "Style", styleNames(), (int) FullOn));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "bars", 1 }, "Bars", StringArray { "1 bar", "2 bars", "4 bars", "8 bars" }, 2));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "variation", 1 }, "Variation", NormalisableRange<float>(0.0f, 100.0f, 1.0f), 40.0f,
                                                AudioParameterFloatAttributes().withStringFromValueFunction([] (float v, int) { return String(roundToInt(v)) + "%"; })));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "master", 1 }, "Master", NormalisableRange<float>(-48.0f, 6.0f, 0.1f), -3.0f,
                                                AudioParameterFloatAttributes().withStringFromValueFunction(dbText)));
    for (int s = 0; s < kNumSlots; ++s) {
        l.add(std::make_unique<AudioParameterFloat>(ParameterID { paramId(s, "vol"), 1 }, niceName(s) + " Volume", NormalisableRange<float>(-48.0f, 6.0f, 0.1f), 0.0f,
                                                    AudioParameterFloatAttributes().withStringFromValueFunction(dbText)));
        l.add(std::make_unique<AudioParameterInt>(ParameterID { paramId(s, "pitch"), 1 }, niceName(s) + " Pitch", -12, 12, 0,
                                                  AudioParameterIntAttributes().withStringFromValueFunction([] (int v, int) { return (v > 0 ? "+" : "") + String(v) + " st"; })));
        l.add(std::make_unique<AudioParameterBool>(ParameterID { paramId(s, "mute"), 1 }, niceName(s) + " Mute", false));
    }
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "midi_only", 1 }, "MIDI Only", false));
    // Added 2026-12-05, after the older parameters (version 2 keeps the old order in a DAW): a SOLO per row and
    // a MUTE per part.
    for (int s = 0; s < kNumSlots; ++s)
        l.add(std::make_unique<AudioParameterBool>(ParameterID { paramId(s, "solo"), 2 }, niceName(s) + " Solo", false));
    for (int p = 0; p < 2; ++p)
        l.add(std::make_unique<AudioParameterBool>(ParameterID { partMuteId(p), 2 }, String("Part ") + (p == 0 ? "A" : "B") + " Mute", false));
    return l;
}

inline juce::String toB64(const void* d, size_t n) { return juce::MemoryBlock(d, n).toBase64Encoding(); }
inline void fromB64(const juce::String& text, void* dst, size_t bytes) {
    juce::MemoryBlock mb;
    if (text.isNotEmpty() && mb.fromBase64Encoding(text)) std::memcpy(dst, mb.getData(), std::min(bytes, mb.getSize()));
}
inline int validGrid(int g) { return (g == 8 || g == 16 || g == 32) ? g : 16; }

// ---- the processor ------------------------------------------------------------------------------------
class Processor final : public juce::AudioProcessor, private juce::Timer {
public:
    struct View {   // what the editor draws: a copy of the patterns plus the sounds they use
        Model model;
        std::array<std::shared_ptr<const Sample>, (size_t) kNumSlots> shot, loop;
        bool canUndo = false, canRedo = false;
    };

    juce::AudioProcessorValueTreeState apvts;
    juce::SharedResourcePointer<Library> lib;
    juce::SharedResourcePointer<SampleCache> cache;
    Engine engine;
    std::atomic<bool> preview { false }, hostPlaying { false };
    std::atomic<double> previewBpm { kPreviewBpm[FullOn] }, hostBpm { 0.0 };
    int shownPart = 0;   // the part the window shows: 0 = A, 1 = B (message thread)
    std::atomic<int> version { 0 };

    Processor()
        : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          apvts(*this, nullptr, "MYCELIA", makeLayout()) {
        styleP = apvts.getRawParameterValue("style");
        barsP = apvts.getRawParameterValue("bars");
        varP = apvts.getRawParameterValue("variation");
        masterP = apvts.getRawParameterValue("master");
        midiOnlyP = apvts.getRawParameterValue("midi_only");
        for (int s = 0; s < kNumSlots; ++s) {
            volP[(size_t) s] = apvts.getRawParameterValue(paramId(s, "vol"));
            pitchP[(size_t) s] = apvts.getRawParameterValue(paramId(s, "pitch"));
            muteP[(size_t) s] = apvts.getRawParameterValue(paramId(s, "mute"));
            soloP[(size_t) s] = apvts.getRawParameterValue(paramId(s, "solo"));
        }
        for (int p = 0; p < 2; ++p) partMuteP[(size_t) p] = apvts.getRawParameterValue(partMuteId(p));
        {
            const juce::ScopedLock sl(editLock);
            commit();
        }
        startTimer(500);
    }
    ~Processor() override { stopTimer(); }

    // ---- AudioProcessor ----
    const juce::String getName() const override { return "Mycelia"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    bool isBusesLayoutSupported(const BusesLayout& l) const override {
        const auto& out = l.getMainOutputChannelSet();
        return l.getMainInputChannelSet().isDisabled()
            && (out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono());
    }
    void prepareToPlay(double sr, int) override { engine.prepare(sr); previewRunning = false; }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override {
        juce::ScopedNoDenormals noDenormals;
        // Notes C1..B1 (36..47, any channel) play the twelve rows: Part A on C1..F1, Part B on F#1..B1.
        // Other notes and messages are left out.
        const int len = buffer.getNumSamples();
        numNotes = 0;
        for (const auto m : midi) {
            const auto msg = m.getMessage();
            if (!msg.isNoteOn()) continue;
            const int slot = msg.getNoteNumber() - kFirstNote;
            if (slot < 0 || slot >= kNumSlots || numNotes >= kMaxNotes) continue;
            noteHits[(size_t) numNotes++] = { juce::jlimit(0, std::max(0, len - 1), m.samplePosition), slot, msg.getFloatVelocity() };
        }
        midi.clear();
        bool playing = false;
        double ppq = 0.0, bpm = 0.0;
        if (auto* head = getPlayHead())
            if (const auto pos = head->getPosition()) {
                const auto p = pos->getPpqPosition();
                const auto b = pos->getBpm();
                playing = pos->getIsPlaying() && p.hasValue() && b.hasValue();
                if (p.hasValue()) ppq = *p;
                if (b.hasValue()) bpm = *b;
            }
        hostPlaying = playing;
        if (bpm > 0.0 && std::isfinite(bpm)) hostBpm = bpm;   // kept while stopped too: the drag handles use it
        if (playing) {
            if (preview.load()) preview = false;   // the song took over
            previewRunning = false;
        } else if (preview.load()) {
            if (!previewRunning) { previewPpq = 0.0; previewRunning = true; }
            bpm = previewBpm.load(); ppq = previewPpq; playing = true;
            previewPpq += buffer.getNumSamples() * bpm / (60.0 * std::max(1.0, getSampleRate()));
        } else {
            previewRunning = false;
        }
        BlockParams bp;
        const auto heard = heardRows();
        for (size_t s = 0; s < (size_t) kNumSlots; ++s) {
            bp.gain[s] = heard[s] ? juce::Decibels::decibelsToGain(volP[s]->load(), -47.95f) : 0.0f;
            bp.pitch[s] = std::pow(2.0, (double) juce::roundToInt(pitchP[s]->load()) / 12.0);
        }
        bp.master = juce::Decibels::decibelsToGain(masterP->load(), -47.95f);
        bp.bars = bars();
        bp.patterns = midiOnlyP->load() < 0.5f;   // MIDI ONLY: the patterns rest, notes still play
        engine.process(buffer, playing, ppq, bpm, bp, noteHits.data(), numNotes);
    }

    // ---- settings the dice read ----
    int bars() const { return kBarChoices[juce::jlimit(0, 3, (int) barsP->load())]; }
    int style() const { return juce::jlimit(0, kNumStyles - 1, (int) styleP->load()); }
    double variation() const { return juce::jlimit(0.0, 1.0, (double) varP->load() / 100.0); }

    View view() const {
        const juce::ScopedLock sl(editLock);
        View v;
        v.model = model; v.shot = shotSmp; v.loop = loopSmp;
        v.canUndo = !undoStack.empty(); v.canRedo = !redoStack.empty();
        return v;
    }
    SlotModel slotNow(int s) const { const juce::ScopedLock sl(editLock); return model.slots[(size_t) s]; }

    // ---- the drag handles (message thread) ----
    // What a row (0..5) or the kit (-1) puts in a file: the patterns as they are now, with the rows' volume
    // and pitch and the master. A row on its own ignores MUTE and SOLO; the kit leaves out the rows you can't hear.
    ExportJob exportJob(int slot) const {
        ExportJob j;
        {
            const juce::ScopedLock sl(editLock);
            j.model = model; j.shot = shotSmp; j.loop = loopSmp;
        }
        const auto heard = heardRows();
        for (size_t s = 0; s < (size_t) kNumSlots; ++s) {
            j.rows[s] = slot < 0 ? heard[s] : (int) s == slot;
            j.params.gain[s] = j.rows[s] ? juce::Decibels::decibelsToGain(volP[s]->load(), -47.95f) : 0.0f;
            j.params.pitch[s] = std::pow(2.0, (double) juce::roundToInt(pitchP[s]->load()) / 12.0);
        }
        j.params.master = juce::Decibels::decibelsToGain(masterP->load(), -47.95f);
        j.params.bars = bars();
        j.bpm = songBpm();
        j.sampleRate = getSampleRate() > 0.0 ? getSampleRate() : 44100.0;
        const juce::String name(slotName(std::max(0, slot)));
        j.what = slot < 0 ? juce::String("Kit") : name.length() <= 2 ? name : niceName(slot);
        j.style = styleNames()[style()];
        return j;
    }

    // STEMS: one file per row that has a sound and can be heard (see heardRows; volume above -inf), from both parts,
    // all handed to one drag. Each file is named after its row: Mycelia_Kick_..., Mycelia_Ethnic_...
    juce::StringArray stemFiles(bool audio) const {
        juce::StringArray paths;
        const auto heard = heardRows();
        for (int s = 0; s < kNumSlots; ++s) {
            if (!heard[(size_t) s] || volP[(size_t) s]->load() <= -47.9f) continue;
            if (const auto f = makeExportFile(exportJob(s), audio); f.existsAsFile()) paths.add(f.getFullPathName());
        }
        return paths;
    }

    // ---- mute and solo (any thread: atomics only) ----
    // A row is heard when its own MUTE and its part's MUTE are off and, while any row is soloed (in either part),
    // it is soloed too. A mute beats a solo.
    std::array<bool, (size_t) kNumSlots> heardRows() const {
        bool anySolo = false;
        for (auto* p : soloP) anySolo = anySolo || p->load() >= 0.5f;
        std::array<bool, (size_t) kNumSlots> h {};
        for (size_t s = 0; s < (size_t) kNumSlots; ++s)
            h[s] = muteP[s]->load() < 0.5f && partMuteP[inPartB((int) s) ? 1u : 0u]->load() < 0.5f
                   && (!anySolo || soloP[s]->load() >= 0.5f);
        return h;
    }
    bool allMuted() const {   // every row muted, by its own MUTE or its part's
        for (int s = 0; s < kNumSlots; ++s)
            if (muteP[(size_t) s]->load() < 0.5f && partMuteP[inPartB(s) ? 1u : 0u]->load() < 0.5f) return false;
        return true;
    }
    // MUTE ALL (message thread): once every row is muted, every mute goes off, rows and parts; otherwise every
    // row's MUTE goes on. Solos stay as they are.
    void toggleMuteAll() {
        const bool unmute = allMuted();
        auto set = [this] (const juce::String& id, bool on) {
            if (auto* p = apvts.getParameter(id); p != nullptr && (p->getValue() >= 0.5f) != on) {
                p->beginChangeGesture(); p->setValueNotifyingHost(on ? 1.0f : 0.0f); p->endChangeGesture();
            }
        };
        for (int s = 0; s < kNumSlots; ++s) set(paramId(s, "mute"), !unmute);
        if (unmute) for (int p = 0; p < 2; ++p) set(partMuteId(p), false);
    }

    // ---- the dice and the edits (message thread) ----
    // part 0 = A, 1 = B, -1 = both (a new Mycelia's first kit).
    void randomizeAll(bool undoable = true, int part = -1) {
        const juce::ScopedLock sl(editLock);
        if (undoable) pushUndo();
        for (int s = 0; s < kNumSlots; ++s)   // kick first, so the bass can sit between the new kicks
            if ((part < 0 || (int) inPartB(s) == part) && !model.slots[(size_t) s].locked) { pickSound(s, true); rollPattern(s); }
        commit();
    }
    void newSound(int s) {
        const juce::ScopedLock sl(editLock);
        pushUndo();
        const bool hadSound = currentPath(model.slots[(size_t) s]).isNotEmpty();
        pickSound(s, true);
        if (!hadSound || patternEmpty(model.slots[(size_t) s]) || s == Sweep) rollPattern(s);   // a sweep's hit follows its sound
        commit();
    }
    void newPattern(int s) {
        const juce::ScopedLock sl(editLock);
        pushUndo();
        if (currentPath(model.slots[(size_t) s]).isEmpty()) pickSound(s, false);
        rollPattern(s);
        commit();
    }
    void setMode(int s, bool loop) {
        const juce::ScopedLock sl(editLock);
        auto& sm = model.slots[(size_t) s];
        if (sm.loopMode == loop || (loop && s == Sweep)) return;   // sweeps are never loops
        pushUndo();
        sm.loopMode = loop;
        if (currentPath(sm).isEmpty()) { pickSound(s, false); rollPattern(s); }
        commit();
    }
    void setGrid(int s, int g) {
        const juce::ScopedLock sl(editLock);
        auto& sm = model.slots[(size_t) s];
        g = validGrid(g);
        if (g == (sm.loopMode ? sm.loop.grid : sm.shot.grid)) return;
        pushUndo();
        if (sm.loopMode) regridLoop(sm.loop, g); else regridShot(sm.shot, g);
        commit();
    }
    void setLocked(int s, bool on) {   // locks are not part of undo
        const juce::ScopedLock sl(editLock);
        model.slots[(size_t) s].locked = on;
        ++version;
    }
    // A step edit also lands on the steps that repeat it, so a longer pattern length keeps the edit.
    void setShotStep(int s, int step, int vel, bool undoable) {
        const juce::ScopedLock sl(editLock);
        auto& p = model.slots[(size_t) s].shot;
        const int n = bars() * p.grid;
        if (step < 0 || step >= n) return;
        if (undoable) pushUndo();
        for (int j = step; j < kMaxBars * p.grid; j += n) p.vel[(size_t) j] = (juce::uint8) juce::jlimit(0, 255, vel);
        commit();
    }
    void setLoopStep(int s, int step, int src, int flags, bool undoable) {
        const juce::ScopedLock sl(editLock);
        auto& p = model.slots[(size_t) s].loop;
        const int n = bars() * p.grid;
        if (step < 0 || step >= n) return;
        if (undoable) pushUndo();
        for (int j = step; j < kMaxBars * p.grid; j += n) {
            p.src[(size_t) j] = (juce::int16) juce::jlimit(-1, 32767, src);
            p.flags[(size_t) j] = (juce::uint8) flags;
        }
        commit();
    }
    void cycleLoopStep(int s, int step) {   // normal > reversed > muted > normal
        const juce::ScopedLock sl(editLock);
        const auto& p = model.slots[(size_t) s].loop;
        if (step < 0 || step >= kMaxSteps) return;
        const int fl = p.flags[(size_t) step];
        const int next = (fl & kMute) != 0 ? 0 : (fl & kRev) != 0 ? (int) kMute : (int) kRev;
        setLoopStep(s, step, p.src[(size_t) step], next, true);
    }
    void undo() {
        const juce::ScopedLock sl(editLock);
        if (undoStack.empty()) return;
        redoStack.push_back(model);
        restoreKeepingLocks(undoStack.back());
        undoStack.pop_back();
        commit();
    }
    void redo() {
        const juce::ScopedLock sl(editLock);
        if (redoStack.empty()) return;
        undoStack.push_back(model);
        restoreKeepingLocks(redoStack.back());
        redoStack.pop_back();
        commit();
    }

    // ---- saved with the song ----
    void getStateInformation(juce::MemoryBlock& dest) override {
        auto xml = apvts.copyState().createXml();
        if (xml == nullptr) return;
        xml->setAttribute("previewBpm", previewBpm.load());
        const juce::ScopedLock sl(editLock);
        for (int s = 0; s < kNumSlots; ++s) {
            const auto& sm = model.slots[(size_t) s];
            auto* e = xml->createNewChildElement("SLOT");
            e->setAttribute("name", juce::String(slotName(s)));
            e->setAttribute("mode", juce::String(sm.loopMode ? "loop" : "shot"));
            e->setAttribute("locked", sm.locked ? 1 : 0);
            auto* sh = e->createNewChildElement("SHOT");
            sh->setAttribute("path", sm.shot.path);
            sh->setAttribute("grid", sm.shot.grid);
            sh->setAttribute("vel", toB64(sm.shot.vel.data(), sizeof(sm.shot.vel)));
            auto* lp = e->createNewChildElement("LOOP");
            lp->setAttribute("path", sm.loop.path);
            lp->setAttribute("bpm", sm.loop.bpm);
            lp->setAttribute("beats", sm.loop.beats);
            lp->setAttribute("grid", sm.loop.grid);
            lp->setAttribute("src", toB64(sm.loop.src.data(), sizeof(sm.loop.src)));
            lp->setAttribute("flags", toB64(sm.loop.flags.data(), sizeof(sm.loop.flags)));
        }
        copyXmlToBinary(*xml, dest);
    }
    void setStateInformation(const void* data, int size) override {
        auto xml = getXmlFromBinary(data, size);
        if (xml == nullptr || !xml->hasTagName(apvts.state.getType().toString())) return;
        Model m;
        for (auto* e : xml->getChildWithTagNameIterator("SLOT")) {
            int s = -1;
            for (int i = 0; i < kNumSlots; ++i) if (e->getStringAttribute("name") == slotName(i)) s = i;
            if (s < 0) continue;
            auto& sm = m.slots[(size_t) s];
            sm.loopMode = e->getStringAttribute("mode") == "loop" && s != Sweep;   // sweeps are never loops
            sm.locked = e->getIntAttribute("locked") != 0;
            if (auto* sh = e->getChildByName("SHOT")) {
                sm.shot.path = sh->getStringAttribute("path");
                sm.shot.grid = validGrid(sh->getIntAttribute("grid", 16));
                fromB64(sh->getStringAttribute("vel"), sm.shot.vel.data(), sizeof(sm.shot.vel));
            }
            if (auto* lp = e->getChildByName("LOOP")) {
                sm.loop.path = lp->getStringAttribute("path");
                sm.loop.bpm = lp->getDoubleAttribute("bpm");
                sm.loop.beats = juce::jlimit(0, 4 * 64, lp->getIntAttribute("beats"));
                sm.loop.grid = validGrid(lp->getIntAttribute("grid", 16));
                fromB64(lp->getStringAttribute("src"), sm.loop.src.data(), sizeof(sm.loop.src));
                fromB64(lp->getStringAttribute("flags"), sm.loop.flags.data(), sizeof(sm.loop.flags));
            }
        }
        if (xml->hasAttribute("previewBpm")) previewBpm = juce::jlimit(100.0, 220.0, xml->getDoubleAttribute("previewBpm", 145.0));
        xml->deleteAllChildElementsWithTagName("SLOT");
        apvts.replaceState(juce::ValueTree::fromXml(*xml));
        const juce::ScopedLock sl(editLock);
        model = m;
        undoStack.clear(); redoStack.clear();
        restored = true;
        commit();
    }

private:
    static const juce::String& currentPath(const SlotModel& sm) { return sm.loopMode ? sm.loop.path : sm.shot.path; }
    static bool patternEmpty(const SlotModel& sm) {
        if (sm.loopMode) return false;   // an untouched loop plays as recorded
        for (auto v : sm.shot.vel) if (v != 0) return false;
        return true;
    }
    // A new sound for the slot's current mode. A new loop keeps the slot's slice pattern. A sweep has to fit
    // inside the pattern (plus a second), when the library has one that does.
    bool pickSound(int s, bool avoidCurrent) {
        auto& sm = model.slots[(size_t) s];
        const double maxSec = s == Sweep ? (bars() * 240.0 / songBpm() + 1.0) * pitchRate(s) : 0.0;
        auto e = lib->pick(s, sm.loopMode, style(), rng, avoidCurrent ? currentPath(sm) : juce::String(), maxSec);
        if (!e) return false;
        if (sm.loopMode) { sm.loop.path = e->path; sm.loop.bpm = e->bpm; sm.loop.beats = e->beats; }
        else sm.shot.path = e->path;
        return true;
    }
    void rollPattern(int s) {
        auto& sm = model.slots[(size_t) s];
        if (sm.loopMode) { rollLoop(sm.loop, bars(), variation(), rng, s == Glitch ? 2.0 : 1.0); return; }
        const auto& kick = model.slots[(size_t) Kick];
        const ShotPat* kickShot = (s == Bass && !kick.loopMode) ? &kick.shot : nullptr;
        rollShot(s, sm.shot, kickShot, style(), bars(), variation(), rng, s == Sweep ? stepsToPeak(s) : 0);
    }
    // 32nds from the start of the slot's sound to its loudest point, at the song's tempo and the row's pitch.
    int stepsToPeak(int s) {
        const auto smp = cache->get(model.slots[(size_t) s].shot.path);
        if (smp == nullptr || smp->length <= 0 || smp->sr <= 0.0) return 0;
        const auto top = std::max_element(smp->peaks.begin(), smp->peaks.end()) - smp->peaks.begin();
        const double sec = ((double) top + 0.5) / 4096.0 * smp->length / smp->sr / pitchRate(s);
        return (int) std::lround(sec * songBpm() * 8.0 / 60.0);
    }
    double songBpm() const {   // the song's tempo, else the preview's
        const double hb = hostBpm.load();
        return hb > 0.0 && std::isfinite(hb) ? hb : previewBpm.load();
    }
    double pitchRate(int s) const { return std::pow(2.0, (double) juce::roundToInt(pitchP[(size_t) s]->load()) / 12.0); }
    void pushUndo() {
        undoStack.push_back(model);
        while (undoStack.size() > 64) undoStack.pop_front();
        redoStack.clear();
    }
    void restoreKeepingLocks(const Model& m) {
        std::array<bool, (size_t) kNumSlots> locks {};
        for (size_t s = 0; s < (size_t) kNumSlots; ++s) locks[s] = model.slots[s].locked;
        model = m;
        for (size_t s = 0; s < (size_t) kNumSlots; ++s) model.slots[s].locked = locks[s];
    }
    // Hand the patterns and their sounds to the audio thread. Called with editLock held.
    void commit() {
        auto st = std::make_shared<EngineState>();
        st->model = model;
        for (size_t s = 0; s < (size_t) kNumSlots; ++s) {
            st->shot[s] = cache->get(model.slots[s].shot.path);
            st->loop[s] = cache->get(model.slots[s].loop.path);
        }
        shotSmp = st->shot; loopSmp = st->loop;
        engine.publish(std::move(st));
        ++version;
    }
    void timerCallback() override {
        engine.collectGarbage();
        cache->trim();
        // A new Mycelia starts with a full kit: once the library is ready, roll every slot once.
        if (!autoRolled && !restored.load() && lib->ready() && lib->size() > 0) {
            autoRolled = true;
            const juce::ScopedLock sl(editLock);
            bool empty = true;
            for (auto& sm : model.slots) empty = empty && sm.shot.path.isEmpty() && sm.loop.path.isEmpty();
            if (empty) randomizeAll(false);
        }
    }

    std::atomic<float>* styleP = nullptr;
    std::atomic<float>* barsP = nullptr;
    std::atomic<float>* varP = nullptr;
    std::atomic<float>* masterP = nullptr;
    std::array<std::atomic<float>*, (size_t) kNumSlots> volP {}, pitchP {}, muteP {}, soloP {};
    std::array<std::atomic<float>*, 2> partMuteP {};
    std::atomic<float>* midiOnlyP = nullptr;
    std::array<NoteHit, (size_t) kMaxNotes> noteHits {};   // this block's notes (audio thread)
    int numNotes = 0;

    mutable juce::CriticalSection editLock;
    Model model;
    std::array<std::shared_ptr<const Sample>, (size_t) kNumSlots> shotSmp, loopSmp;
    std::deque<Model> undoStack, redoStack;
    juce::Random rng { juce::Random::getSystemRandom().nextInt64() };
    std::atomic<bool> restored { false };
    bool autoRolled = false;
    bool previewRunning = false;   // audio thread
    double previewPpq = 0.0;       // audio thread

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Processor)
};

// ---- the step grid of one slot ------------------------------------------------------------------------
class StepLane : public juce::Component {
public:
    StepLane(Processor& p, const Processor::View& v, int s) : proc(p), view(v), slot(s) {}

    void paint(juce::Graphics& g) override {
        const auto& sm = view.model.slots[(size_t) slot];
        const int grid = sm.loopMode ? sm.loop.grid : sm.shot.grid;
        const int n = numSteps();
        const float W = (float) getWidth(), H = (float) getHeight();
        g.fillAll(kPanel);
        if (n <= 0 || W <= 0.0f) return;
        const float sw = W / (float) n, gap = sw >= 5.0f ? 1.0f : 0.0f;
        const int perBeat = std::max(1, grid / 4);
        for (int i = 0; i < n; ++i) {
            g.setColour(((i / perBeat) % 2) == 0 ? kCellHi : kCell);
            g.fillRect((float) i * sw + gap, 0.0f, std::max(1.0f, sw - gap), H);
        }
        if (sm.loopMode) paintLoop(g, sm.loop, n, sw, gap, H); else paintShot(g, sm.shot, n, sw, gap, H);
        g.setColour(kBone.withAlpha(0.3f));   // bar lines
        for (int b = 1; b < n / grid; ++b) g.fillRect((float) (b * grid) * sw - 0.5f, 0.0f, 1.0f, H);
        if ((sm.loopMode ? sm.loop.path : sm.shot.path).isEmpty()) {
            g.setColour(kDim); g.setFont(mono(11.0f));
            g.drawText("no sound yet - press NEW SOUND", getLocalBounds(), juce::Justification::centred);
        }
        if (proc.engine.uiPlaying.load()) {   // playhead
            const double beats = 4.0 * proc.bars();
            double pos = std::fmod(proc.engine.uiPpq.load(), beats);
            if (pos < 0.0) pos += beats;
            g.setColour(kBone.withAlpha(0.9f));
            g.fillRect((float) (pos / beats) * W - 0.75f, 0.0f, 1.5f, H);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override {
        from = last = stepAt(e.x);
        dragged = false;
        if (from < 0) return;
        const auto sm = proc.slotNow(slot);
        loopEdit = sm.loopMode;
        if (!loopEdit) {
            erasing = sm.shot.vel[(size_t) from] != 0;
            proc.setShotStep(slot, from, erasing ? 0 : velAt(e.y), true);
        } else {
            copySrc = sm.loop.sliceAt(from);
            copyFlags = sm.loop.flags[(size_t) from] & kRev;   // a copy takes the slice and its direction
        }
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (from < 0) return;
        const int i = stepAt(juce::jlimit(0, std::max(0, getWidth() - 1), e.x));
        if (i < 0) return;
        if (!loopEdit) {
            if (i != last || !erasing) proc.setShotStep(slot, i, erasing ? 0 : velAt(e.y), false);   // paint, or set how loud
        } else if (i != last) {
            proc.setLoopStep(slot, i, copySrc, copyFlags, !dragged);
            dragged = true;
        }
        last = i;
    }
    void mouseUp(const juce::MouseEvent&) override {
        if (loopEdit && !dragged && from >= 0) proc.cycleLoopStep(slot, from);
        from = -1;
    }
    void mouseDoubleClick(const juce::MouseEvent& e) override {
        const int i = stepAt(e.x);
        if (i >= 0 && proc.slotNow(slot).loopMode) proc.setLoopStep(slot, i, -1, 0, true);   // back to its own slice
    }

private:
    int numSteps() const {
        const auto& sm = view.model.slots[(size_t) slot];
        return proc.bars() * (sm.loopMode ? sm.loop.grid : sm.shot.grid);
    }
    int stepAt(int x) const {
        const int n = numSteps();
        if (n <= 0 || x < 0 || x >= getWidth()) return -1;
        return juce::jlimit(0, n - 1, (int) ((juce::int64) x * n / getWidth()));
    }
    int velAt(int y) const {   // higher in the lane = louder
        const float t = 1.0f - juce::jlimit(0.0f, 1.0f, (float) y / (float) std::max(1, getHeight()));
        return juce::jlimit(30, 255, (int) std::lround(30.0f + t * 260.0f));
    }

    void paintShot(juce::Graphics& g, const ShotPat& p, int n, float sw, float gap, float H) {
        for (int i = 0; i < n; ++i) {
            const int v = p.vel[(size_t) i];
            if (v == 0) continue;
            const float t = (float) v / 255.0f, h = (H - 4.0f) * (0.18f + 0.82f * t);
            g.setColour(kLime.withAlpha(0.45f + 0.55f * t));
            g.fillRect((float) i * sw + gap, H - 2.0f - h, std::max(1.0f, sw - gap), h);
        }
    }

    // Each step shows the slice it plays: purple waveform, mirrored when reversed, grey when muted;
    // a lime arrow marks reversed steps and a bone dot a slice moved from elsewhere in the loop.
    void paintLoop(juce::Graphics& g, const LoopPat& p, int n, float sw, float gap, float H) {
        const auto& smp = view.loop[(size_t) slot];
        const int L = p.slices();
        if (smp == nullptr || L <= 0 || smp->length <= 0) return;
        const double len = smp->loopLength(p.bpm, p.beats), total = (double) smp->length;
        const float mid = H * 0.5f, amp = H * 0.5f - 5.0f;
        for (int i = 0; i < n; ++i) {
            const int fl = p.flags[(size_t) i];
            const bool rev = (fl & kRev) != 0, muted = (fl & kMute) != 0;
            const int sl = p.sliceAt(i);
            const double a = sl * len / L, b = (sl + 1) * len / L;
            const float x0 = (float) i * sw + gap, x1 = (float) (i + 1) * sw;
            const int px0 = (int) std::floor(x0), px1 = std::max(px0 + 1, (int) std::ceil(x1));
            g.setColour(muted ? kLine.brighter(0.2f) : kPurple);
            for (int px = px0; px < px1; ++px) {
                double t0 = juce::jlimit(0.0, 1.0, ((double) px - x0) / std::max(1e-3, (double) (x1 - x0)));
                double t1 = juce::jlimit(0.0, 1.0, ((double) px + 1.0 - x0) / std::max(1e-3, (double) (x1 - x0)));
                if (rev) { const double r0 = 1.0 - t1; t1 = 1.0 - t0; t0 = r0; }
                const int k0 = juce::jlimit(0, 4095, (int) ((a + (b - a) * t0) / total * 4096.0));
                const int k1 = juce::jlimit(k0 + 1, 4096, (int) std::ceil((a + (b - a) * t1) / total * 4096.0));
                float pk = 0.0f;
                for (int k = k0; k < k1; ++k) pk = std::max(pk, smp->peaks[(size_t) k]);
                const float h = std::max(0.5f, pk * amp);
                g.fillRect((float) px, mid - h, 1.0f, 2.0f * h);
            }
            if (rev) {
                g.setColour(kLime);
                if (sw >= 8.0f) {
                    juce::Path tri;
                    tri.addTriangle(x0 + 2.0f, 6.0f, x0 + 7.0f, 3.0f, x0 + 7.0f, 9.0f);
                    g.fillPath(tri);
                } else {
                    g.fillRect(x0, 0.0f, std::max(1.0f, x1 - x0), 2.0f);
                }
            }
            if (muted) { g.setColour(kBone.withAlpha(0.45f)); g.drawLine(x0 + 1.0f, 3.0f, x1 - 1.0f, H - 3.0f, 1.0f); }
            if (sw >= 6.0f && p.src[(size_t) i] >= 0 && sl != ((i % L) + L) % L) {
                g.setColour(kBone); g.fillEllipse(x1 - 5.0f, 2.0f, 3.0f, 3.0f);
            }
        }
    }

    Processor& proc;
    const Processor::View& view;
    const int slot;
    int from = -1, last = -1, copySrc = 0, copyFlags = 0;
    bool erasing = false, dragged = false, loopEdit = false;
};

// The note that plays a row (Ableton and Logic names: 36 = C1) and the whole map, for the tooltips.
inline juce::String noteName(int slot) { return juce::MidiMessage::getMidiNoteName(kFirstNote + slot, true, true, 3); }
inline juce::String noteMap() {
    juce::StringArray parts;
    for (int s = 0; s < kNumSlots; ++s) parts.add(noteName(s) + " " + slotName(s));
    return parts.joinIntoString(", ");
}

// A handle to drag into the song: the file (for the stems, one file per row) is made when the drag starts and
// stays in ~/Music/Mycelia, where the song plays it from.
class DragOut : public juce::Component, public juce::SettableTooltipClient {
public:
    std::function<juce::File()> make;   // writes the file; an empty File = nothing to drag yet
    std::function<juce::StringArray()> makeAll;   // the stems: several files in one drag (empty = nothing yet)

    explicit DragOut(juce::String text) : label(std::move(text)) { setMouseCursor(juce::MouseCursor::DraggingHandCursor); }
    void paint(juce::Graphics& g) override {
        const bool hot = isMouseOverOrDragging();
        const auto r = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(hot ? kCellHi : kCell); g.fillRect(r);
        g.setColour(hot ? kPurple : kLine); g.drawRect(r, 1.0f);
        g.setColour(kDim);   // grip dots: this is dragged, not clicked
        for (int i = 0; i < 3; ++i) {
            g.fillRect(5.0f, r.getCentreY() - 4.0f + 3.0f * (float) i, 2.0f, 2.0f);
            g.fillRect(8.0f, r.getCentreY() - 4.0f + 3.0f * (float) i, 2.0f, 2.0f);
        }
        g.setColour(kBone); g.setFont(mono(11.0f, true));
        g.drawText(label, getLocalBounds().withTrimmedLeft(8), juce::Justification::centred);
    }
    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (started || e.getDistanceFromDragStart() < 4 || (!make && !makeAll)) return;
        started = true;   // one drag, one set of files
        juce::StringArray paths;
        if (makeAll) paths = makeAll();
        else if (const auto f = make(); f.existsAsFile()) paths.add(f.getFullPathName());
        if (!paths.isEmpty())
            juce::DragAndDropContainer::performExternalDragDropOfFiles(paths, false, this);
    }
    void mouseUp(const juce::MouseEvent&) override { started = false; repaint(); }

private:
    juce::String label;
    bool started = false;
};

// A row's name sits in a 42 px label. The long Part B names (ETHNIC, SHAKER, GLITCH) don't fit at 13 px, so each
// part gets the largest size, up to 13, at which all six of its names fit: the rows of a part match, Part A keeps 13.
constexpr int kNameW = 42;
inline float nameFontSize(int slot) {
    const int first = inPartB(slot) ? kPartSize : 0;
    const float room = (float) kNameW - 4.0f;   // the label's border is 2 px on each side
    float size = 13.0f;
    for (bool fits = false; !fits && size > 8.0f; ) {
        fits = true;
        for (int s = first; s < first + kPartSize; ++s)
            fits = fits && juce::GlyphArrangement::getStringWidth(mono(size, true), slotName(s)) <= room;
        if (!fits) size -= 0.5f;
    }
    return size;
}

// ---- one slot: its controls and its step grid ---------------------------------------------------------
class SlotRow : public juce::Component {
public:
    SlotRow(Processor& p, const Processor::View& v, int s) : proc(p), view(v), slot(s), lane(p, v, s) {
        name.setText(slotName(s), juce::dontSendNotification);
        styleLabel(name, nameFontSize(s), kLime, true);
        name.setInterceptsMouseClicks(false, false);
        styleLabel(sound, 11.0f, kDim);
        for (auto* b : { &shotB, &loopB, &lockB, &muteB, &soloB, &newSoundB, &newPatB }) addAndMakeVisible(b);
        addAndMakeVisible(name); addAndMakeVisible(sound); addAndMakeVisible(gridBox);
        addAndMakeVisible(vol); addAndMakeVisible(pitch); addAndMakeVisible(lane);

        shotB.onClick = [this] { proc.setMode(slot, false); };
        loopB.onClick = [this] { proc.setMode(slot, true); };
        shotB.setTooltip("Play one-shots on the step grid");
        loopB.setTooltip("Play a loop cut into slices, one per step");
        if (slot == Sweep) { loopB.setEnabled(false); loopB.setTooltip("Sweeps always play whole, as one-shots"); }
        lockB.setClickingTogglesState(true);
        lockB.onClick = [this] { proc.setLocked(slot, lockB.getToggleState()); };
        lockB.setTooltip("RANDOMIZE ALL leaves a locked slot alone");
        muteB.setClickingTogglesState(true);
        muteA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc.apvts, paramId(s, "mute"), muteB);
        muteB.setTooltip("Mute this row");
        soloB.setClickingTogglesState(true);
        soloB.setColour(juce::TextButton::buttonOnColourId, kLime);
        soloB.setColour(juce::TextButton::textColourOnId, kBlack);
        soloA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc.apvts, paramId(s, "solo"), soloB);
        soloB.setTooltip("Solo: while any row is soloed, only the soloed rows play, in both parts (a muted row stays quiet)");
        newSoundB.onClick = [this] { proc.newSound(slot); };
        newPatB.onClick = [this] { proc.newPattern(slot); };
        newSoundB.setTooltip("Another sound from your packs, same pattern");
        newPatB.setTooltip("A new pattern for this sound");
        gridBox.addItem("1/8", 8); gridBox.addItem("1/16", 16); gridBox.addItem("1/32", 32);
        gridBox.setTooltip("Steps per bar (for a loop: slices per bar)");
        gridBox.onChange = [this] { if (const int id = gridBox.getSelectedId(); id > 0) proc.setGrid(slot, id); };

        barSlider(vol); barSlider(pitch);
        pitch.setComponentID("bipolar");
        volA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(proc.apvts, paramId(s, "vol"), vol);
        pitchA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(proc.apvts, paramId(s, "pitch"), pitch);
        prefix(vol, "VOL"); prefix(pitch, "PITCH");
        addAndMakeVisible(midiOut); addAndMakeVisible(wavOut);
        midiOut.make = [this] { return makeExportFile(proc.exportJob(slot), false); };
        wavOut.make = [this] { return makeExportFile(proc.exportJob(slot), true); };
        midiOut.setTooltip("Drag onto a MIDI track: this pattern as a clip on " + noteName(s) + " (played into Mycelia, "
                           + noteName(s) + " plays " + slotName(s) + ")");
        wavOut.setTooltip("Drag onto an audio track: this row as audio at the song's tempo");
    }

    void paint(juce::Graphics& g) override {
        g.setColour(kLine);
        g.fillRect(12, getHeight() - 1, getWidth() - 24, 1);
    }
    void resized() override {
        int x = 12;
        auto place = [&] (juce::Component& c, int w, int y, int gapAfter = 3) { c.setBounds(x, y, w, 24); x += w + gapAfter; };
        place(name, kNameW, 6); place(shotB, 36, 6, 0); place(loopB, 36, 6); place(gridBox, 54, 6);
        place(lockB, 38, 6); place(muteB, 19, 6, 0); place(soloB, 19, 6); place(newSoundB, 68, 6); place(newPatB, 80, 6);
        x = 12;
        place(sound, 196, 38); place(vol, 108, 38); place(pitch, 108, 38);
        lane.setBounds(444, 4, getWidth() - 444 - 12 - 56, getHeight() - 8);
        midiOut.setBounds(getWidth() - 60, 6, 48, 24);
        wavOut.setBounds(getWidth() - 60, 38, 48, 24);
    }
    void refresh() {
        const auto& sm = view.model.slots[(size_t) slot];
        shotB.setToggleState(!sm.loopMode, juce::dontSendNotification);
        loopB.setToggleState(sm.loopMode, juce::dontSendNotification);
        lockB.setToggleState(sm.locked, juce::dontSendNotification);
        gridBox.setSelectedId(sm.loopMode ? sm.loop.grid : sm.shot.grid, juce::dontSendNotification);
        const auto& path = sm.loopMode ? sm.loop.path : sm.shot.path;
        const auto& smp = sm.loopMode ? view.loop[(size_t) slot] : view.shot[(size_t) slot];
        juce::String text;
        if (path.isEmpty()) text = "no sound yet";
        else {
            text = juce::File(path).getFileNameWithoutExtension();
            if (smp == nullptr) text = "missing: " + text;
            else if (sm.loopMode && sm.loop.bpm > 0.0) text = juce::String(juce::roundToInt(sm.loop.bpm)) + " | " + text;
        }
        sound.setText(text, juce::dontSendNotification);
        sound.setColour(juce::Label::textColourId, (smp == nullptr && path.isNotEmpty()) ? kPurple : kDim);
        sound.setTooltip(path);
        lane.repaint();
    }
    // Dim the name of a row that can't be heard: muted, its part muted, or another row soloed.
    void setHeard(bool h) {
        if (h == heard) return;
        heard = h;
        name.setColour(juce::Label::textColourId, h ? kLime : kDim);
    }

private:
    Processor& proc;
    const Processor::View& view;
    const int slot;
    bool heard = true;
public:
    StepLane lane;
private:
    juce::Label name, sound;
    juce::TextButton shotB { "SHOT" }, loopB { "LOOP" }, lockB { "LOCK" }, muteB { "M" }, soloB { "S" },
                     newSoundB { "NEW SOUND" }, newPatB { "NEW PATTERN" };
    juce::ComboBox gridBox;
    juce::Slider vol, pitch;
    DragOut midiOut { "MIDI" }, wavOut { "WAV" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> muteA, soloA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> volA, pitchA;
};

// ---- the window ---------------------------------------------------------------------------------------
class Editor final : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit Editor(Processor& p) : AudioProcessorEditor(p), proc(p) {
        using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
        using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
        view = proc.view();
        seenVersion = proc.version.load();

        styleBox.addItemList(styleNames(), 1);
        barsBox.addItemList({ "1 BAR", "2 BARS", "4 BARS", "8 BARS" }, 1);
        styleA = std::make_unique<CA>(proc.apvts, "style", styleBox);
        barsA = std::make_unique<CA>(proc.apvts, "bars", barsBox);
        styleBox.setTooltip("Style: which packs and tempos the dice prefer, and how the patterns move");
        barsBox.setTooltip("Pattern length");
        styleBox.onChange = [this] {   // each style has its own preview tempo
            const int i = styleBox.getSelectedItemIndex();
            if (i >= 0 && i < kNumStyles) { proc.previewBpm = kPreviewBpm[i]; bpm.setValue(kPreviewBpm[i], juce::dontSendNotification); }
        };
        barSlider(variation);
        varA = std::make_unique<SA>(proc.apvts, "variation", variation);
        prefix(variation, "VARIATION");
        variation.setTooltip("How much the dice change from bar to bar: fills, rolls, drops");
        barSlider(master);
        masterA = std::make_unique<SA>(proc.apvts, "master", master);
        prefix(master, "MASTER");
        barSlider(bpm);
        bpm.setRange(100.0, 220.0, 1.0);
        bpm.textFromValueFunction = [] (double v) { return juce::String(juce::roundToInt(v)) + " BPM"; };
        bpm.setValue(proc.previewBpm.load(), juce::dontSendNotification);
        bpm.updateText();
        bpm.onValueChange = [this] { proc.previewBpm = bpm.getValue(); };
        bpm.setTooltip("Preview tempo (in a song, Mycelia follows the song's tempo)");

        randomB.setColour(juce::TextButton::buttonColourId, kLime);
        randomB.setColour(juce::TextButton::textColourOffId, kBlack);
        playB.setClickingTogglesState(true);
        playB.setColour(juce::TextButton::buttonOnColourId, kLime);
        playB.setColour(juce::TextButton::textColourOnId, kBlack);
        playB.setTooltip("Preview without starting the song");
        packsB.setTooltip("Open the list of folders Mycelia scans");
        rescanB.setTooltip("Scan the folders again");
        randomB.onClick = [this] { proc.randomizeAll(true, part); };
        undoB.onClick = [this] { proc.undo(); };
        redoB.onClick = [this] { proc.redo(); };
        playB.onClick = [this] { proc.preview = playB.getToggleState(); };
        packsB.onClick = [this] { proc.lib->packsFile().startAsProcess(); };
        rescanB.onClick = [this] { proc.lib->rescan(); updateStatus(); };
        midiOnlyB.setClickingTogglesState(true);
        midiOnlyA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc.apvts, "midi_only", midiOnlyB);
        midiOnlyB.setTooltip("The patterns rest; only notes from the song play the rows: " + noteMap());
        kitMidi.make = [this] { return makeExportFile(proc.exportJob(-1), false); };
        kitWav.make = [this] { return makeExportFile(proc.exportJob(-1), true); };
        kitMidi.setTooltip("Drag onto a MIDI track: every row's pattern in one clip (" + noteMap() + "); rows that are muted or silenced by a solo are left out");
        kitWav.setTooltip("Drag onto an audio track: the kit as audio at the song's tempo; rows that are muted or silenced by a solo are left out");
        stemsMidi.makeAll = [this] { return proc.stemFiles(false); };
        stemsWav.makeAll = [this] { return proc.stemFiles(true); };
        stemsMidi.setTooltip("Drag into the song: one MIDI clip per row, both parts; rows that are muted, silenced by a solo or silent are left out");
        stemsWav.setTooltip("Drag into the song: one audio file per row at the song's tempo, both parts; rows that are muted, silenced by a solo or silent are left out");
        partA.onClick = [this] { showPart(0); };
        partB.onClick = [this] { showPart(1); };
        partA.setTooltip("Part A, the groove: kick, bass, hats, clap, perc, fx (notes " + noteName(0) + " to " + noteName(kPartSize - 1) + ")");
        partB.setTooltip("Part B, FX and percussion: ethnic, toms, shaker, glitch, zap, sweep (notes " + noteName(kPartSize) + " to "
                         + noteName(kNumSlots - 1) + "). Both parts play together; this picks the six rows you see");
        for (int pm = 0; pm < 2; ++pm) {
            auto& b = partMute[(size_t) pm];
            b.setButtonText("M");
            b.setClickingTogglesState(true);
            partMuteAtt[(size_t) pm] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc.apvts, partMuteId(pm), b);
            b.setTooltip(juce::String("Mute Part ") + (pm == 0 ? "A" : "B") + ": its six rows go quiet; their own M and S stay as they are");
        }
        muteAllB.onClick = [this] { proc.toggleMuteAll(); updateMutes(); };
        muteAllB.setTooltip("MUTE ALL mutes every row of both parts. Once all are muted it reads UNMUTE ALL: "
                            "every M goes off, rows and parts (solos stay)");

        styleLabel(status, 11.0f, kDim);
        styleLabel(hint, 11.0f, kDim);
        hint.setText("SHOT: click adds or removes a hit (higher = louder), drag paints  |  "
                     "LOOP: click = reverse, mute, normal; drag a slice onto other steps to copy it; double-click restores it",
                     juce::dontSendNotification);
        for (auto* c : std::initializer_list<juce::Component*> { &styleBox, &barsBox, &variation, &randomB, &undoB, &redoB,
                                                                 &playB, &bpm, &packsB, &rescanB, &status, &midiOnlyB,
                                                                 &kitMidi, &kitWav, &master, &hint, &partA, &partB,
                                                                 &stemsMidi, &stemsWav, &muteAllB, &partMute[0], &partMute[1] })
            addAndMakeVisible(c);
        for (int s = 0; s < kNumSlots; ++s) {
            rows[(size_t) s] = std::make_unique<SlotRow>(proc, view, s);
            addAndMakeVisible(*rows[(size_t) s]);
        }
        showPart(proc.shownPart);
        setSize(1180, 568);
        setLookAndFeel(&look);
        refresh();
        updateMutes();
        startTimerHz(30);
    }
    ~Editor() override { stopTimer(); setLookAndFeel(nullptr); }

    void paint(juce::Graphics& g) override {
        g.fillAll(kBlack);
        g.setColour(kBone); g.setFont(mono(30.0f, true));
        g.drawText("MYCELIA", 16, 8, 260, 34, juce::Justification::centredLeft);
        g.setColour(kPurple); g.setFont(mono(11.0f));
        g.drawText("PSY DRUM PATTERNS FROM YOUR OWN PACKS", 16, 42, 262, 16, juce::Justification::centredLeft);
        g.setColour(kPurple.withAlpha(0.6f));
        g.fillRect(0, 66, getWidth(), 1);
    }
    void resized() override {
        int x = 284;
        auto place = [&] (juce::Component& c, int w) { c.setBounds(x, 12, w, 24); x += w + 6; };
        place(styleBox, 128); place(barsBox, 76); place(variation, 140); place(randomB, 124);
        place(undoB, 50); place(redoB, 50); place(playB, 50); place(bpm, 86); place(packsB, 58); place(rescanB, 64);
        const int mx = getWidth() - 16 - 150;   // line 2: status, MIDI ONLY, the kit's drag handles, master
        master.setBounds(mx, 42, 150, 18);
        kitWav.setBounds(mx - 66, 42, 60, 18);
        kitMidi.setBounds(mx - 132, 42, 60, 18);
        midiOnlyB.setBounds(mx - 222, 42, 84, 18);
        status.setBounds(284, 42, mx - 222 - 8 - 284, 18);
        partA.setBounds(12, 72, 118, 22);   // line 3: the parts with their mutes, MUTE ALL, and the stems of every row
        partMute[0].setBounds(130, 72, 22, 22);
        partB.setBounds(158, 72, 118, 22);
        partMute[1].setBounds(276, 72, 22, 22);
        muteAllB.setBounds(310, 72, 92, 22);
        stemsWav.setBounds(getWidth() - 12 - 92, 72, 92, 22);
        stemsMidi.setBounds(getWidth() - 12 - 92 - 6 - 92, 72, 92, 22);
        for (int s = 0; s < kNumSlots; ++s) rows[(size_t) s]->setBounds(0, 100 + (s % kPartSize) * 70, getWidth(), 70);
        hint.setBounds(16, 528, getWidth() - 32, 22);
    }

private:
    // A and B are two sets of six rows on the same lines. Both parts always play; the switch only picks the six
    // rows on screen, and RANDOMIZE ALL rolls that part alone.
    void showPart(int p) {
        part = juce::jlimit(0, 1, p);
        proc.shownPart = part;
        partA.setToggleState(part == 0, juce::dontSendNotification);
        partB.setToggleState(part == 1, juce::dontSendNotification);
        for (int s = 0; s < kNumSlots; ++s) rows[(size_t) s]->setVisible((int) inPartB(s) == part);
        randomB.setTooltip(juce::String("New sounds and new patterns for every row of Part ") + (part == 0 ? "A" : "B")
                           + " that is not locked; the other part stays as it is");
    }
    void refresh() {
        for (auto& r : rows) r->refresh();
        undoB.setEnabled(view.canUndo);
        redoB.setEnabled(view.canRedo);
        updateStatus();
    }
    void updateStatus() {
        juce::String s = proc.lib->status();
        if (proc.hostPlaying.load()) s << "  |  following your song at " << juce::String(proc.hostBpm.load(), 1) << " BPM";
        else if (proc.preview.load()) s << "  |  preview at " << juce::String(juce::roundToInt(proc.previewBpm.load())) << " BPM";
        status.setText(s, juce::dontSendNotification);
    }
    // The mute buttons follow the parameters (the song can change them too): MUTE ALL lights up and reads
    // UNMUTE ALL once every row is muted, and a row that can't be heard dims its name.
    void updateMutes() {
        const bool all = proc.allMuted();
        if (muteAllB.getToggleState() != all) {
            muteAllB.setToggleState(all, juce::dontSendNotification);
            muteAllB.setButtonText(all ? "UNMUTE ALL" : "MUTE ALL");
        }
        const auto heard = proc.heardRows();
        for (int s = 0; s < kNumSlots; ++s) rows[(size_t) s]->setHeard(heard[(size_t) s]);
    }
    void timerCallback() override {
        const int v = proc.version.load(), b = proc.bars();
        if (v != seenVersion) { seenVersion = v; view = proc.view(); refresh(); }
        const bool playing = proc.engine.uiPlaying.load();
        if (playing || wasPlaying || b != seenBars) for (auto& r : rows) r->lane.repaint();
        wasPlaying = playing; seenBars = b;
        if (playB.getToggleState() != proc.preview.load()) playB.setToggleState(proc.preview.load(), juce::dontSendNotification);
        if (++ticks % 15 == 0) updateStatus();
        updateMutes();
    }

    Processor& proc;
    Look look;
    Processor::View view;
    int seenVersion = -1, seenBars = -1, ticks = 0;
    bool wasPlaying = false;
    juce::ComboBox styleBox, barsBox;
    juce::Slider variation, bpm, master;
    juce::TextButton randomB { "RANDOMIZE ALL" }, undoB { "UNDO" }, redoB { "REDO" }, playB { "PLAY" },
                     packsB { "PACKS" }, rescanB { "RESCAN" };
    juce::Label status, hint;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> styleA, barsA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> varA, masterA;
    std::array<std::unique_ptr<SlotRow>, (size_t) kNumSlots> rows;
    juce::TextButton midiOnlyB { "MIDI ONLY" };
    DragOut kitMidi { "KIT MIDI" }, kitWav { "KIT WAV" };
    DragOut stemsMidi { "STEMS MIDI" }, stemsWav { "STEMS WAV" };
    juce::TextButton partA { "A  GROOVE" }, partB { "B  FX + PERC" };
    int part = 0;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> midiOnlyA;
    juce::TextButton muteAllB { "MUTE ALL" };
    std::array<juce::TextButton, 2> partMute;   // each part's M, beside its tab
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 2> partMuteAtt;
    juce::TooltipWindow tips { this, 700 };
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }

} // namespace myc

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new myc::Processor(); }
